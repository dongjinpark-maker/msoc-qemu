/*
 * init of the Linux part of scripts/serror_test.sh: loads /msoc_buserr_test.ko with the
 * operation of buserr=<op> from the kernel command line. The kernel is expected to panic in
 * that call; if it does not, this says so and powers the machine off.
 */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

int main(void)
{
    static char cmd[4096], arg[64] = "op=";
    char *p;
    int fd, n;

    mkdir("/proc", 0755);
    mount("proc", "/proc", "proc", 0, NULL);
    fd = open("/proc/cmdline", O_RDONLY);
    n = read(fd, cmd, sizeof(cmd) - 1);
    close(fd);
    cmd[n > 0 ? n : 0] = 0;
    p = strstr(cmd, "buserr=");
    if (p) {
        sscanf(p + 7, "%59[a-z_]", arg + 3);
    }
    fd = open("/msoc_buserr_test.ko", O_RDONLY);
    n = syscall(SYS_finit_module, fd, arg, 0);
    printf("NO PANIC: module with \"%s\" returned %d (%m)\n", arg, n);
    fflush(stdout);
    sync();
    reboot(RB_POWER_OFF);
    return 0;
}
