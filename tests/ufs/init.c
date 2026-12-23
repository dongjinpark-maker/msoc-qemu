/*
 * init of the UFS test (scripts/ufs_test.sh): the prebuilt GKI kernel, this program and the
 * UFS host driver as its whole user space. It loads the driver, waits for the logical units,
 * runs the tests named on the kernel command line (ufs_test=<name>,<name>...) and powers the
 * machine off.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <time.h>
#include <unistd.h>
#include <linux/fs.h>

#define BS 4096
static int failed;

static void result(const char *what, int ok, const char *more)
{
    printf("%s  %s%s%s\n", ok ? "PASS" : "FAIL", what, more[0] ? ": " : "", more);
    failed |= !ok;
}

static int read_text(const char *path, char *buf, size_t size)
{
    int fd = open(path, O_RDONLY);
    ssize_t n = fd < 0 ? -1 : read(fd, buf, size - 1);

    if (fd >= 0) {
        close(fd);
    }
    buf[n > 0 ? n : 0] = 0;
    buf[strcspn(buf, "\n")] = 0;
    return n > 0 ? 0 : -1;
}

static double now(void)
{
    struct timespec t;

    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static void fill(uint32_t *p, uint64_t block, uint32_t seed)
{
    uint32_t x = seed ^ (uint32_t)(block * 2654435761u) ^ 0x5a5a5a5a;

    for (int i = 0; i < BS / 4; i++) {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        p[i] = x;
    }
}

/* GKI has no devtmpfs: make the node from the numbers in sysfs */
static int try_open_lu(int lun, int flags)
{
    char path[160], dev[32], name[64] = "";
    unsigned major, minor;
    struct dirent *e;
    DIR *d;

    snprintf(path, sizeof(path), "/sys/class/scsi_device/0:0:0:%d/device/block", lun);
    d = opendir(path);
    while (d && (e = readdir(d))) {
        if (e->d_name[0] != '.') {
            snprintf(path, sizeof(path), "/sys/class/block/%.50s/dev", e->d_name);
            if (!read_text(path, dev, sizeof(dev)) &&
                sscanf(dev, "%u:%u", &major, &minor) == 2) {
                snprintf(name, sizeof(name), "/dev/%.50s", e->d_name);
                mknod(name, S_IFBLK | 0600, makedev(major, minor));
            }
        }
    }
    if (d) {
        closedir(d);
    }
    return name[0] ? open(name, flags | O_DIRECT) : -1;
}

/* the disk of a unit comes a little later than the unit */
static int open_lu(int lun, int flags)
{
    int fd = -1;

    for (int i = 0; i < 50 && fd < 0; i++) {
        fd = try_open_lu(lun, flags);
        if (fd < 0) {
            usleep(100000);
        }
    }
    return fd;
}

/* write and read back, @len bytes at a time, all over the unit */
static int rw_pass(int fd, uint64_t blocks, size_t len, int count, uint32_t seed)
{
    uint8_t *w, *r;
    int bad = 0;

    if (posix_memalign((void **)&w, BS, len) || posix_memalign((void **)&r, BS, len)) {
        return -1;
    }
    for (int i = 0; i < count && !bad; i++) {
        uint64_t b = ((uint64_t)i * 7919 * (len / BS)) % (blocks - len / BS);

        for (size_t o = 0; o < len; o += BS) {
            fill((uint32_t *)(w + o), b + o / BS, seed + i);
        }
        if (pwrite(fd, w, len, b * BS) != (ssize_t)len) {
            bad = errno ? errno : 1;
        } else if (pread(fd, r, len, b * BS) != (ssize_t)len) {
            bad = errno ? errno : 1;
        } else if (memcmp(w, r, len)) {
            bad = 1000;
        }
    }
    free(w);
    free(r);
    return bad;
}

static void test_rw(void)
{
    static const size_t len[] = { 4096, 65536, 524288, 1048576 };
    uint64_t size = 0;
    char more[128];
    int fd = open_lu(0, O_RDWR);

    if (fd < 0) {
        result("write and read back", 0, "no unit 0");
        return;
    }
    ioctl(fd, BLKGETSIZE64, &size);
    for (unsigned i = 0; i < sizeof(len) / sizeof(len[0]); i++) {
        int n = len[i] == 4096 ? 400 : 60;
        double t = now();
        int bad = rw_pass(fd, size / BS, len[i], n, 1 + i);

        t = now() - t;
        snprintf(more, sizeof(more), "%zu KiB x %d, %.1f MB/s, result %d", len[i] / 1024, n,
                 2.0 * n * len[i] / t / 1e6, bad);
        result("write and read back", !bad, more);
    }
    result("flush", !fsync(fd), "");
    close(fd);
}

struct job {
    pthread_t t;
    int fd, index, bad;
    uint64_t first, blocks;
};

static void *job_main(void *arg)
{
    struct job *j = arg;
    uint8_t *w, *r;

    if (posix_memalign((void **)&w, BS, 32768) || posix_memalign((void **)&r, BS, 32768)) {
        j->bad = 1;
        return NULL;
    }
    for (int i = 0; i < 300 && !j->bad; i++) {
        uint64_t b = j->first + (uint64_t)i * 8 % (j->blocks - 8);

        for (int o = 0; o < 8; o++) {
            fill((uint32_t *)(w + o * BS), b + o, 77 + j->index);
        }
        if (pwrite(j->fd, w, 32768, b * BS) != 32768 || pread(j->fd, r, 32768, b * BS) != 32768 ||
            memcmp(w, r, 32768)) {
            j->bad = 1;
        }
    }
    return NULL;
}

/* many commands in flight at the same time */
static void test_parallel(void)
{
    enum { JOBS = 32 };
    static struct job job[JOBS];
    uint64_t size = 0;
    int bad = 0, fd = open_lu(0, O_RDWR);
    char more[64];
    double t = now();

    if (fd < 0) {
        result("32 writers and readers at once", 0, "no unit 0");
        return;
    }
    ioctl(fd, BLKGETSIZE64, &size);
    for (int i = 0; i < JOBS; i++) {
        job[i].fd = fd;
        job[i].index = i;
        job[i].blocks = size / BS / JOBS;
        job[i].first = i * job[i].blocks;
        pthread_create(&job[i].t, NULL, job_main, &job[i]);
    }
    for (int i = 0; i < JOBS; i++) {
        pthread_join(job[i].t, NULL);
        bad += job[i].bad;
    }
    snprintf(more, sizeof(more), "%.1f s, %d bad", now() - t, bad);
    result("32 writers and readers at once", !bad, more);
    close(fd);
}

/* reads after idle times: the driver has put the link into hibernate and gated the clocks */
static void test_idle(void)
{
    static uint8_t buf[BS] __attribute__((aligned(BS)));
    int bad = 0, fd = open_lu(0, O_RDONLY);
    char count[96] = "", more[128];

    for (int i = 0; i < 10; i++) {
        usleep(300000);
        bad += fd < 0 || pread(fd, buf, BS, (off_t)i * BS) != BS;
    }
    usleep(300000);
    /* how often the driver gated the clocks, from its own counter */
    read_text("/sys/kernel/ufs/ah8_cnt_show", count, sizeof(count));
    snprintf(more, sizeof(more), "%d bad; %s", bad, count);
    result("reads after idle times", !bad, more);
    if (fd >= 0) {
        close(fd);
    }
}

/* one read, with the time it takes: for commands that hang and are aborted */
static void test_read1(void)
{
    static uint8_t buf[BS] __attribute__((aligned(BS)));
    char more[64];
    int fd = open_lu(0, O_RDONLY);
    double t = now();
    ssize_t n = fd < 0 ? -1 : pread(fd, buf, BS, 0);

    snprintf(more, sizeof(more), "%zd bytes after %.1f s", n, now() - t);
    result("one read", n == BS, more);
}

static void show_units(void)
{
    char path[96], v[5][64];
    struct dirent *e;
    DIR *d = opendir("/sys/class/scsi_device");

    while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.') {
            continue;
        }
        static const char *const f[] = { "vendor", "model", "type", "queue_depth", "state" };
        for (int i = 0; i < 5; i++) {
            snprintf(path, sizeof(path), "/sys/class/scsi_device/%.20s/device/%s", e->d_name, f[i]);
            read_text(path, v[i], sizeof(v[i]));
        }
        printf("unit  %s vendor %s model %s type %s depth %s %s\n", e->d_name, v[0], v[1], v[2],
               v[3], v[4]);
    }
    if (d) {
        closedir(d);
    }
}

#include "rpmb.h"
#include "crypt.h"

static int count_units(void)
{
    struct dirent *e;
    DIR *d = opendir("/sys/class/scsi_device");
    int n = 0;

    while (d && (e = readdir(d))) {
        n += e->d_name[0] != '.';
    }
    if (d) {
        closedir(d);
    }
    return n;
}

int main(void)
{
    static char cmdline[2048];
    char *want;
    int fd, n = 0;

    mount("proc", "/proc", "proc", 0, NULL);
    mount("sysfs", "/sys", "sysfs", 0, NULL);
    mknod("/dev/console", S_IFCHR | 0600, makedev(5, 1));
    fd = open("/dev/console", O_RDWR);
    dup2(fd, 0);
    dup2(fd, 1);
    dup2(fd, 2);
    setvbuf(stdout, NULL, _IOLBF, 0);
    read_text("/proc/cmdline", cmdline, sizeof(cmdline));

    /* the wrapping key of FMP, before the UFS driver looks for it */
    fd = open("/msoc_fmp_test.ko", O_RDONLY);
    if (fd >= 0) {
        static char args[256];

        read_text("/fmp_args", args, sizeof(args));
        n = syscall(SYS_finit_module, fd, args, 0);
        result("load msoc_fmp_test.ko", !n, n ? strerror(errno) : "");
    }
    fd = open("/ufs-exynos-core.ko", O_RDONLY);
    n = syscall(SYS_finit_module, fd, "", 0);
    result("load ufs-exynos-core.ko", !n, n ? strerror(errno) : "");
    fd = open("/sg.ko", O_RDONLY);
    if (fd >= 0) {
        n = syscall(SYS_finit_module, fd, "", 0);
        result("load sg.ko", !n, n ? strerror(errno) : "");
    }

    /* the units come up one by one: wait until nothing new appears for a second */
    for (int i = 0, last = -1, same = 0; i < 600 && same < 10; i++) {
        int c = count_units();

        same = c && c == last ? same + 1 : 0;
        last = c;
        usleep(100000);
    }
    show_units();
    result("units found", count_units() > 0, "");

    want = strstr(cmdline, "ufs_test=");
    want = want ? want + 9 : "";
    want[strcspn(want, " ")] = 0;
    for (char *t = strtok(want, ","); t; t = strtok(NULL, ",")) {
        if (!strcmp(t, "rw")) {
            test_rw();
        } else if (!strcmp(t, "parallel")) {
            test_parallel();
        } else if (!strcmp(t, "idle")) {
            test_idle();
        } else if (!strcmp(t, "read1")) {
            test_read1();
        } else if (!strcmp(t, "rpmb")) {
            test_rpmb();
        } else if (!strcmp(t, "rpmb_kept")) {
            test_rpmb_kept();
        } else if (!strcmp(t, "crypt")) {
            test_crypt();
        } else if (!strcmp(t, "crypt_speed")) {
            test_crypt_speed();
        } else {
            result(t, 0, "no such test");
        }
    }
    printf("RESULT %s\n", failed ? "FAIL" : "PASS");
    sync();
    reboot(RB_POWER_OFF);
    return 0;
}
