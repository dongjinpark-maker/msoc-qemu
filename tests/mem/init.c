/*
 * init of scripts/mem_test.sh: makes a swap area on /dev/zram0, runs /memstress with the words
 * of memstress=<a>,<b>... from the kernel command line and powers the machine off.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/swap.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <sys/ioctl.h>
#include <linux/fs.h>
#include <unistd.h>

static void load(const char *path)
{
    int fd = open(path, O_RDONLY);

    if (fd < 0 || syscall(SYS_finit_module, fd, "", 0)) {
        printf("FAIL  %s: %m\n", path);
    }
    close(fd);
}

static void put(const char *path, const char *value)
{
    int fd = open(path, O_WRONLY);

    if (fd < 0 || write(fd, value, strlen(value)) < 0) {
        printf("FAIL  %s: %m\n", path);
    }
    close(fd);
}

int main(void)
{
    static char cmd[4096], page[4096];
    char *argv[32] = { "/memstress" };
    int n = 1, fd, s = -1;
    unsigned long long size = 0;
    unsigned maj, min;

    mkdir("/proc", 0755); mkdir("/sys", 0755); mkdir("/dev", 0755);
    mount("proc", "/proc", "proc", 0, NULL);
    mount("sysfs", "/sys", "sysfs", 0, NULL);
    mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
    fd = open("/dev/console", O_RDWR);
    dup2(fd, 0); dup2(fd, 1); dup2(fd, 2);
    setvbuf(stdout, NULL, _IOLBF, 0);

    load("/zsmalloc.ko");
    load("/zram.ko");
    put("/sys/block/zram0/comp_algorithm", "lz4");
    put("/sys/block/zram0/disksize", "268435456");
    fd = open("/sys/block/zram0/dev", O_RDONLY);        /* GKI has no devtmpfs */
    if (fd >= 0 && read(fd, page, 32) > 0 && sscanf(page, "%u:%u", &maj, &min) == 2) {
        mknod("/dev/zram0", S_IFBLK | 0600, makedev(maj, min));
    }
    close(fd);
    memset(page, 0, sizeof(page));
    fd = open("/dev/zram0", O_RDWR);
    if (fd < 0 || ioctl(fd, BLKGETSIZE64, &size)) {
        perror("FAIL  /dev/zram0");
    } else {
        unsigned *h = (unsigned *)(page + 1024);

        h[0] = 1;                       /* version */
        h[1] = size / 4096 - 1;         /* last page */
        memcpy(page + 4086, "SWAPSPACE2", 10);
        if (pwrite(fd, page, 4096, 0) != 4096 || fsync(fd) || close(fd) || swapon("/dev/zram0", 0)) {
            perror("FAIL  swapon");
        }
        printf("swap of %llu MiB on /dev/zram0\n", size >> 20);
    }
    fd = open("/proc/cmdline", O_RDONLY);
    if (read(fd, cmd, sizeof(cmd) - 1) > 0) {
        char *p = strstr(cmd, "memstress=");

        cmd[strcspn(cmd, "\n")] = 0;
        if (p) {
            p += 10;
            p[strcspn(p, " ")] = 0;
            for (p = strtok(p, ","); p && n < 31; p = strtok(NULL, ",")) {
                argv[n++] = p;
            }
        }
    }
    if (!fork()) {
        execv(argv[0], argv);
        perror("FAIL  /memstress");
        _exit(1);
    }
    wait(&s);
    sync();
    reboot(RB_POWER_OFF);
    return s;
}
