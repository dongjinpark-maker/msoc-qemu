/*
 * memstress: does a page keep its content while its mapping changes?
 *
 * Several processes with several threads each check and rewrite patterned
 * pages; other threads take the same pages out to swap, move them, drop them
 * or change their protection.  A cpu that keeps an old translation, a page
 * that comes back wrong from swap, or a DMA into a freed page shows as a page
 * whose words are not what was last written.
 *
 *   aarch64-linux-gnu-gcc -static -O2 -pthread -o build/apps/memstress tests/mem/memstress.c
 *   adb push build/apps/memstress /data/local/tmp/
 *   adb shell su 0 /data/local/tmp/memstress -s 60 [-p procs] [-t threads] [-m MiB] [-o ops]
 *
 * ops: any of  s swap out   f stop the process, swap all of it out, continue
 *              r mremap a new page over the old one   d drop and refill
 *              w write-protect and unprotect          (default: all)
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef MADV_PAGEOUT
#define MADV_PAGEOUT 21
#endif
#define PG 4096
#define WORDS (PG / 8)

struct slot { atomic_int lock; uint32_t gen; };
struct stats { atomic_ulong checks, writes, bad, zero, old, healed, op[5], operr[5]; };

static struct stats *st;            /* shared by all processes */
static uint64_t *mem;               /* the pages under test, anonymous, private */
static struct slot *slot;           /* locked in memory */
static size_t npages;
static int seconds = 60, procs = 4, threads = 4, mib = 16;
static const char *ops = "sfrdw";
static const char opname[] = "sfrdw";
static time_t end;
static uint64_t me;                 /* pid, part of the pattern */

static uint64_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec; }
static uint64_t rnd(uint64_t *s) { *s ^= *s << 13; *s ^= *s >> 7; *s ^= *s << 17; return *s; }
static uint64_t pat(size_t i, uint32_t gen, int w)
{
    uint64_t x = (me << 40) ^ ((uint64_t)i << 20) ^ ((uint64_t)gen << 9) ^ w;
    x *= 0x9e3779b97f4a7c15ull;
    return x ^ (x >> 29) ^ 1;
}
static void fill(uint64_t *p, size_t i, uint32_t gen)
{
    for (int w = 0; w < WORDS; w++) p[w] = pat(i, gen, w);
}
static void lock(size_t i)
{
    int z = 0;
    while (!atomic_compare_exchange_weak_explicit(&slot[i].lock, &z, 1, memory_order_acquire, memory_order_relaxed)) {
        z = 0; sched_yield();
    }
}
static void unlock(size_t i) { atomic_store_explicit(&slot[i].lock, 0, memory_order_release); }

/* the page is locked; returns 0 if every word is right */
static int check(size_t i)
{
    volatile uint64_t *p = mem + i * WORDS;
    uint32_t gen = slot[i].gen;
    int bad = 0, zero = 0, old = 0, first = -1, still = 0;
    uint64_t seen = 0;

    atomic_fetch_add_explicit(&st->checks, 1, memory_order_relaxed);
    for (int w = 0; w < WORDS; w++) {
        uint64_t v = p[w];
        if (v == pat(i, gen, w)) continue;
        if (first < 0) { first = w; seen = v; }
        bad++; zero += v == 0; old += v == pat(i, gen - 1, w);
    }
    if (!bad) return 0;
    int cpu = sched_getcpu();
    usleep(20000);
    for (int w = 0; w < WORDS; w++) still += p[w] != pat(i, gen, w);
    atomic_fetch_add(&st->bad, 1);
    if (zero == bad) atomic_fetch_add(&st->zero, 1);
    if (old == bad) atomic_fetch_add(&st->old, 1);
    if (!still) atomic_fetch_add(&st->healed, 1);
    printf("BAD pid %d cpu %d page %zu gen %u: %d words wrong (%d zero, %d previous), first %d = %016lx, 20 ms later %d wrong\n",
           getpid(), cpu, i, gen, bad, zero, old, first, (unsigned long)seen, still);
    fflush(stdout);
    fill(mem + i * WORDS, i, ++slot[i].gen);
    return 1;
}

static void did(int op, int ok) { atomic_fetch_add(ok ? &st->op[op] : &st->operr[op], 1); }

static void *worker(void *arg)
{
    uint64_t s = 88172645463325252ull * ((uintptr_t)arg + 1) + getpid();
    while (now() < (uint64_t)end)
        for (int k = 0; k < 200; k++) {
            size_t i = rnd(&s) % npages;
            lock(i);
            check(i);
            if (rnd(&s) & 1) {
                fill(mem + i * WORDS, i, ++slot[i].gen);
                atomic_fetch_add_explicit(&st->writes, 1, memory_order_relaxed);
            }
            unlock(i);
        }
    return NULL;
}

static void *changer(void *arg)
{
    uint64_t s = 1181783497276652981ull * ((uintptr_t)arg + 1) + getpid();
    size_t nops = strlen(ops);
    while (now() < (uint64_t)end) {
        size_t i = rnd(&s) % npages;
        uint64_t *p = mem + i * WORDS;
        switch (ops[rnd(&s) % nops]) {
        case 's': {     /* no lock: the kernel has to get this right by itself */
            size_t n = 1 + rnd(&s) % 256;
            if (i + n > npages) n = npages - i;
            did(0, !madvise(p, n * PG, MADV_PAGEOUT));
            break; }
        case 'r': {
            uint64_t *q = mmap(NULL, PG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (q == MAP_FAILED) { did(2, 0); break; }
            lock(i);
            fill(q, i, slot[i].gen + 1);
            int ok = mremap(q, PG, PG, MREMAP_MAYMOVE | MREMAP_FIXED, p) == p;
            if (ok) slot[i].gen++;
            unlock(i);
            if (!ok) munmap(q, PG);
            did(2, ok);
            break; }
        case 'd':
            lock(i);
            did(3, !madvise(p, PG, MADV_DONTNEED));
            fill(p, i, ++slot[i].gen);
            unlock(i);
            break;
        case 'w':
            lock(i);
            did(4, !mprotect(p, PG, PROT_READ) && !mprotect(p, PG, PROT_READ | PROT_WRITE));
            fill(p, i, ++slot[i].gen);
            unlock(i);
            break;
        }
    }
    return NULL;
}

static void child(int to_parent)
{
    pthread_t t[64];
    int n = 0;
    me = getpid();
    npages = (size_t)mib << 8;
    mem = mmap(NULL, npages * PG, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    slot = mmap(NULL, npages * sizeof(*slot), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED || slot == MAP_FAILED) { perror("mmap"); _exit(2); }
    madvise(mem, npages * PG, MADV_NOHUGEPAGE);
    mlock(slot, npages * sizeof(*slot));
    for (size_t i = 0; i < npages; i++) fill(mem + i * WORDS, i, slot[i].gen = 1);
    if (write(to_parent, &mem, sizeof(mem)) != sizeof(mem)) _exit(2);
    for (long i = 0; i < threads; i++) pthread_create(&t[n++], NULL, worker, (void *)i);
    if (strpbrk(ops, "srdw")) pthread_create(&t[n++], NULL, changer, (void *)99L);
    while (n) pthread_join(t[--n], NULL);
    for (size_t i = 0; i < npages; i++) check(i);
    _exit(0);
}

int main(int argc, char **argv)
{
    int c;
    while ((c = getopt(argc, argv, "s:p:t:m:o:")) != -1)
        switch (c) {
        case 's': seconds = atoi(optarg); break;
        case 'p': procs = atoi(optarg); break;
        case 't': threads = atoi(optarg); break;
        case 'm': mib = atoi(optarg); break;
        case 'o': ops = optarg; break;
        default: return 2;
        }
    if (threads > 60 || procs > 64) return 2;
    st = mmap(NULL, sizeof(*st), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    end = now() + seconds;
    pid_t pid[64]; void *base[64]; int pfd[64];
    for (int i = 0; i < procs; i++) {
        int fd[2];
        if (pipe(fd)) return 2;
        pid[i] = fork();
        if (!pid[i]) child(fd[1]);
        if (read(fd[0], &base[i], sizeof(base[i])) != sizeof(base[i])) return 2;
        pfd[i] = syscall(SYS_pidfd_open, pid[i], 0);
    }
    /* what the app freezer does: stop, swap everything out, let it run again */
    while (strchr(ops, 'f') && now() < (uint64_t)end) {
        for (int i = 0; i < procs; i++) {
            struct iovec v = { base[i], (size_t)mib << 20 };
            kill(pid[i], SIGSTOP);
            usleep(20000);
            did(1, syscall(SYS_process_madvise, pfd[i], &v, 1, MADV_PAGEOUT, 0) >= 0);
            kill(pid[i], SIGCONT);
        }
        usleep(100000);
    }
    int died = 0;
    for (int i = 0; i < procs; i++) {
        int s; waitpid(pid[i], &s, 0);
        if (s) { died++; printf("process %d ended with status 0x%x\n", pid[i], s); }
    }
    printf("%d processes x %d threads, %d MiB each, %d s: %lu pages checked, %lu rewritten\n",
           procs, threads, mib, seconds, st->checks, st->writes);
    for (int i = 0; i < 5; i++)
        if (st->op[i] || st->operr[i]) printf("  op %c: %lu done, %lu failed\n", opname[i], st->op[i], st->operr[i]);
    printf("bad pages %lu (all zero %lu, previous content %lu, right 20 ms later %lu)\n",
           st->bad, st->zero, st->old, st->healed);
    printf("RESULT %s\n", st->bad || died ? "FAIL" : "PASS");
    return st->bad || died;
}
