// Store buffering (SB) litmus test for the guest's memory ordering, with C11 seq_cst atomics.
// AArch64: a seq_cst store is STLR and a seq_cst load is LDAR; the architecture orders a
// store-release before a later load-acquire (RCsc), so r1 == 0 && r2 == 0 must never happen.
//   mode "sc":    stlr; ldar            (QEMU v11.1.0: forbidden outcome seen; fixed in v11.1.4)
//   mode "fence": str; dmb ish; ldr     (control)
// Build (Trusty's clang, the NDK sysroot) and run on the device:
//   C=src/trusty/prebuilts/clang/host/linux-x86/clang-r596125/bin
//   S=src/ndk/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/sysroot
//   $C/clang --target=aarch64-linux-android35 --sysroot=$S -O2 -fPIE -pie -fuse-ld=lld \
//       -o /tmp/sb_litmus scripts/sb_litmus.c
//   adb push /tmp/sb_litmus /data/local/tmp/ && adb shell /data/local/tmp/sb_litmus sc 200000 2 5
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static _Atomic int x, y;
static _Atomic int go_a, go_b, done_a, done_b;
static int r1, r2;
static long iters;
static int use_fence;

static void pin(int cpu) {
    cpu_set_t s;
    CPU_ZERO(&s);
    CPU_SET(cpu, &s);
    sched_setaffinity(0, sizeof(s), &s);
}

static void *thread_a(void *arg) {
    pin(*(int *)arg);
    for (long i = 1; i <= iters; i++) {
        while (atomic_load_explicit(&go_a, memory_order_acquire) != i) {}
        if (use_fence) {
            atomic_store_explicit(&x, 1, memory_order_relaxed);
            atomic_thread_fence(memory_order_seq_cst);
            r1 = atomic_load_explicit(&y, memory_order_relaxed);
        } else {
            atomic_store_explicit(&x, 1, memory_order_seq_cst);
            r1 = atomic_load_explicit(&y, memory_order_seq_cst);
        }
        atomic_store_explicit(&done_a, i, memory_order_release);
    }
    return NULL;
}

static void *thread_b(void *arg) {
    pin(*(int *)arg);
    for (long i = 1; i <= iters; i++) {
        while (atomic_load_explicit(&go_b, memory_order_acquire) != i) {}
        if (use_fence) {
            atomic_store_explicit(&y, 1, memory_order_relaxed);
            atomic_thread_fence(memory_order_seq_cst);
            r2 = atomic_load_explicit(&x, memory_order_relaxed);
        } else {
            atomic_store_explicit(&y, 1, memory_order_seq_cst);
            r2 = atomic_load_explicit(&x, memory_order_seq_cst);
        }
        atomic_store_explicit(&done_b, i, memory_order_release);
    }
    return NULL;
}

int main(int argc, char **argv) {
    if (argc < 5) {
        fprintf(stderr, "usage: %s sc|fence iterations cpuA cpuB\n", argv[0]);
        return 2;
    }
    use_fence = strcmp(argv[1], "fence") == 0;
    iters = atol(argv[2]);
    int ca = atoi(argv[3]), cb = atoi(argv[4]);
    pthread_t ta, tb;
    pthread_create(&ta, NULL, thread_a, &ca);
    pthread_create(&tb, NULL, thread_b, &cb);
    long both_zero = 0;
    for (long i = 1; i <= iters; i++) {
        atomic_store_explicit(&x, 0, memory_order_relaxed);
        atomic_store_explicit(&y, 0, memory_order_relaxed);
        atomic_thread_fence(memory_order_seq_cst);
        atomic_store_explicit(&go_a, i, memory_order_release);
        atomic_store_explicit(&go_b, i, memory_order_release);
        while (atomic_load_explicit(&done_a, memory_order_acquire) != i ||
               atomic_load_explicit(&done_b, memory_order_acquire) != i) {}
        if (r1 == 0 && r2 == 0) both_zero++;
    }
    pthread_join(ta, NULL);
    pthread_join(tb, NULL);
    printf("mode %s: %ld iterations, r1 == r2 == 0 in %ld\n", argv[1], iters, both_zero);
    return 0;
}
