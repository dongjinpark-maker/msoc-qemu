/*
 * Inline encryption (FMP), part of tests/ufs/init.c. The kernel's dm-default-key puts an
 * encryption key on every request, the UFS driver puts the key into a key slot of the
 * controller, and the controller does the work. scripts/ufs_test.sh afterwards decrypts the
 * disk image with another implementation.
 */
#include <linux/dm-ioctl.h>
#include <sys/uio.h>

#define SG_SCSI_RESET_IOCTL 0x2284
#define SG_SCSI_RESET_TO_HOST 3
/* data unit number of block 0: the numbers pass 2^32 at block 100 */
#define CRYPT_DUN0 0xffffff9cULL
#define CRYPT_KEPT_BLOCKS 1024      /* checked by ufs_test.sh, with seed 77 */

/*
 * With a driver for wrapped keys: number n in /blobs is the wrapped form of the key that
 * scripts/ufs_test.sh knows as number n. The ones after the good ones are:
 */
#define BLOB_SIZE 128
#define BLOB_KEY_CHANGED 41         /* one bit of the wrapped key */
#define BLOB_OTHER_BOOT 42          /* wrapped with another wrapping key */
#define BLOB_SECRET_CHANGED 43      /* one bit of the half that only the TA looks at */

static int crypt_wrapped(void)
{
    return !access("/blobs", R_OK);
}

/* the kernel has one file for each type of key that the device takes */
static int crypt_key_type(const char *name)
{
    char path[80];

    snprintf(path, sizeof(path), "/sys/class/block/sda/queue/crypto/%s", name);
    return !access(path, F_OK);
}

/* a crypt device over all of @lu, with key number @n; returns it opened, or -1 */
static int crypt_open(int lu, int n)
{
    struct { struct dm_ioctl io; struct dm_target_spec spec; char params[1024]; } d;
    char dev[32], path[64], key[2 * BLOB_SIZE + 1];
    uint8_t blob[BLOB_SIZE];
    int wrapped = crypt_wrapped(), fd;
    unsigned major, minor;
    struct stat st;
    uint64_t size;
    int ctl;

    mkdir("/dev/mapper", 0755);
    mknod("/dev/mapper/control", S_IFCHR | 0600, makedev(10, 236));
    ctl = open("/dev/mapper/control", O_RDWR);
    if (ctl < 0 || fstat(lu, &st) || ioctl(lu, BLKGETSIZE64, &size)) {
        return -1;
    }
    if (wrapped) {
        fd = open("/blobs", O_RDONLY);
        if (pread(fd, blob, BLOB_SIZE, n * BLOB_SIZE) != BLOB_SIZE) {
            return -1;
        }
        close(fd);
    }
    for (int i = 0; i < (wrapped ? BLOB_SIZE : 64); i++) {
        sprintf(key + i * 2, "%02x", wrapped ? blob[i] : (i * 3 + n * 17 + 1) & 0xff);
    }
    memset(&d, 0, sizeof(d));
    d.io.version[0] = DM_VERSION_MAJOR;
    d.io.data_size = sizeof(d);
    d.io.data_start = sizeof(d.io);
    snprintf(d.io.name, sizeof(d.io.name), "crypt%d", n);
    if (ioctl(ctl, DM_DEV_CREATE, &d.io)) {
        return -1;
    }
    d.io.data_size = sizeof(d);
    d.io.data_start = sizeof(d.io);
    d.io.target_count = 1;
    d.io.flags = 0;
    d.io.dev = 0;           /* the name says which device */
    d.spec.length = size / 512;
    strcpy(d.spec.target_type, "default-key");
    snprintf(d.params, sizeof(d.params),
             "aes-xts-plain64 %s %llu %u:%u 0 %d allow_discards sector_size:4096 "
             "iv_large_sectors%s", key, CRYPT_DUN0 * 8, major(st.st_rdev), minor(st.st_rdev),
             wrapped ? 4 : 3, wrapped ? " wrappedkey_v0" : "");
    if (ioctl(ctl, DM_TABLE_LOAD, &d.io)) {
        return -1;
    }
    d.io.data_size = sizeof(d.io);
    d.io.flags = 0;
    d.io.dev = 0;
    if (ioctl(ctl, DM_DEV_SUSPEND, &d.io)) {        /* without the flag: resume */
        return -1;
    }
    close(ctl);
    snprintf(path, sizeof(path), "/sys/class/block/dm-%u/dev", minor(d.io.dev));
    if (read_text(path, dev, sizeof(dev)) || sscanf(dev, "%u:%u", &major, &minor) != 2) {
        return -1;
    }
    snprintf(path, sizeof(path), "/dev/crypt%d", n);
    mknod(path, S_IFBLK | 0600, makedev(major, minor));
    return open(path, O_RDWR | O_DIRECT);
}

/* blocks that lie apart in memory, in one request */
static int crypt_scattered(int fd, uint8_t *mem, uint8_t *back)
{
    struct iovec v[16];

    for (int i = 0; i < 16; i++) {
        fill((uint32_t *)(mem + (i * 5 % 16) * 2 * BS), 5000 + i, 9);
        v[i] = (struct iovec){ mem + (i * 5 % 16) * 2 * BS, BS };
    }
    if (pwritev(fd, v, 16, 5000 * BS) != 16 * BS) {
        return errno;
    }
    for (int i = 0; i < 16; i++) {
        v[i].iov_base = back + (i * 3 % 16) * 2 * BS;
    }
    if (preadv(fd, v, 16, 5000 * BS) != 16 * BS) {
        return errno;
    }
    for (int i = 0; i < 16; i++) {
        if (memcmp(back + (i * 3 % 16) * 2 * BS, mem + (i * 5 % 16) * 2 * BS, BS)) {
            return 1000;
        }
    }
    return 0;
}

/* CRYPT_KEPT_BLOCKS from the start, written or compared */
static int crypt_kept(int fd, int write, uint8_t *mem, uint8_t *back)
{
    size_t len = CRYPT_KEPT_BLOCKS * BS;

    for (int b = 0; b < CRYPT_KEPT_BLOCKS; b++) {
        fill((uint32_t *)(mem + b * BS), b, 77);
    }
    if (write) {
        return pwrite(fd, mem, len, 0) == (ssize_t)len ? 0 : errno;
    }
    memset(back, 0, len);
    return pread(fd, back, len, 0) != (ssize_t)len ? errno : memcmp(mem, back, len) ? 1000 : 0;
}

/* the first @n of the 40 keys: what was written with them is read back */
static int crypt_40(const int *fds, int n, uint8_t *mem, uint8_t *back)
{
    int bad = 0;

    for (int i = 0; i < n; i++) {
        fill((uint32_t *)mem, i, 5);
        bad += pread(fds[i], back, BS, (6000LL + i) * BS) != BS || memcmp(mem, back, BS);
    }
    return bad;
}

static void fmp_valid(const char *value)
{
    int fd = open("/sys/module/msoc_fmp_test/parameters/valid", O_WRONLY);

    if (fd < 0 || write(fd, value, 1) != 1) {
        result("wrapping key on and off", 0, strerror(errno));
    }
    close(fd);
}

/* Keys that FMP does not unwrap. fds: the 40 devices, whose keys do not all fit into the slots. */
static void test_wrapped_refused(int lu, const int *fds, uint8_t *mem, uint8_t *back)
{
    static const struct { int blob; const char *name; int accepted; } t[] = {
        { BLOB_KEY_CHANGED, "wrapped key with a changed bit", 0 },
        { BLOB_OTHER_BOOT, "wrapped key of another boot", 0 },
        { BLOB_SECRET_CHANGED, "changed secret, which FMP does not see", 1 },
    };
    char more[64];
    int fd, bad, lost;

    for (int i = 0; i < 3; i++) {
        bad = crypt_40(fds, 32, mem, back);     /* all slots are taken */
        fd = crypt_open(lu, t[i].blob);
        errno = 0;
        bad += fd < 0 || (pread(fd, back, BS, 0) == BS) != t[i].accepted;
        snprintf(more, sizeof(more), "%d bad, %s", bad, strerror(errno));
        result(t[i].name, !bad, more);
        lost = crypt_40(fds, 32, mem, back);
        snprintf(more, sizeof(more), "%d lost", lost);
        result("  the 32 keys in the slots still work", !lost, more);
    }

    crypt_40(fds, 32, mem, back);
    fmp_valid("0");
    fill((uint32_t *)mem, 39, 5);
    bad = pread(fds[39], back, BS, 6039LL * BS) == BS;
    fmp_valid("1");
    bad += pread(fds[39], back, BS, 6039LL * BS) != BS || memcmp(mem, back, BS);
    snprintf(more, sizeof(more), "%d bad", bad);
    result("no wrapping key: refused, then accepted", !bad, more);
}

static void test_crypt(void)
{
    static const size_t lens[] = { 4096, 65536, 524288, 1048576 };
    char more[200], slots[16], dun[16], mode[16];
    const char *type = crypt_wrapped() ? "hw_wrapped" : "raw";
    uint8_t *mem, *back;
    int lu = open_lu(0, O_RDWR), fd, bad, fds[40], reset = SG_SCSI_RESET_TO_HOST;

    if (posix_memalign((void **)&mem, BS, CRYPT_KEPT_BLOCKS * BS) ||
        posix_memalign((void **)&back, BS, CRYPT_KEPT_BLOCKS * BS)) {
        return;
    }
    read_text("/sys/class/block/sda/queue/crypto/num_keyslots", slots, sizeof(slots));
    read_text("/sys/class/block/sda/queue/crypto/max_dun_bits", dun, sizeof(dun));
    read_text("/sys/class/block/sda/queue/crypto/modes/AES-256-XTS", mode, sizeof(mode));
    snprintf(more, sizeof(more), "%s slots, DUN of %s bits, AES-256-XTS with units of %s, "
             "%s keys", slots, dun, mode, type);
    result("encryption by the controller", !strcmp(slots, "32") && !strcmp(dun, "64") &&
           !strcmp(mode, "0x1000") &&
           crypt_key_type("hw_wrapped_keys") == crypt_wrapped() &&
           crypt_key_type("raw_keys") == !crypt_wrapped(), more);

    fd = crypt_open(lu, 0);
    result("device with a key", fd >= 0, fd < 0 ? strerror(errno) : "");
    if (fd < 0) {
        return;
    }
    for (int i = 0; i < 4; i++) {
        double t = now();

        bad = rw_pass(fd, 60000, lens[i], lens[i] == 4096 ? 400 : 60, 100 + i);
        snprintf(more, sizeof(more), "%zu KiB at a time, %.1f s, error %d", lens[i] / 1024,
                 now() - t, bad);
        result("encrypted write and read", !bad, more);
    }
    bad = crypt_scattered(fd, mem, back);
    snprintf(more, sizeof(more), "error %d", bad);
    result("encrypted, 16 pieces of memory", !bad, more);

    /* more keys than slots, all on the same blocks' neighbours */
    bad = 0;
    for (int i = 0; i < 40; i++) {
        fds[i] = crypt_open(lu, i + 1);
        fill((uint32_t *)mem, i, 5);
        bad += fds[i] < 0 || pwrite(fds[i], mem, BS, (6000LL + i) * BS) != BS;
    }
    for (int i = 0; i < 40; i++) {
        fill((uint32_t *)mem, i, 5);
        bad += pread(fds[i], back, BS, (6000LL + i) * BS) != BS || memcmp(mem, back, BS);
        /* and with the key of the neighbour it is something else */
        bad += pread(fds[(i + 1) % 40], back, BS, (6000LL + i) * BS) != BS ||
               !memcmp(mem, back, BS);
    }
    snprintf(more, sizeof(more), "%d bad", bad);
    result("40 keys in 32 slots", !bad, more);
    if (crypt_wrapped()) {
        test_wrapped_refused(lu, fds, mem, back);
    }

    bad = crypt_kept(fd, 1, mem, back);
    bad = bad ? bad : crypt_kept(fd, 0, mem, back);
    bad = bad ? bad : crypt_kept(lu, 0, mem, back) == 1000 ? 0 : 2000;
    snprintf(more, sizeof(more), "error %d", bad);
    result("the unit itself holds other data", !bad, more);

    usleep(500000);
    bad = crypt_kept(fd, 0, mem, back);
    snprintf(more, sizeof(more), "error %d", bad);
    result("encrypted read after an idle time", !bad, more);

    bad = ioctl(lu, SG_SCSI_RESET_IOCTL, &reset) ? errno : 0;
    snprintf(more, sizeof(more), "error %d", bad);
    result("reset of the controller", !bad, more);
    bad = crypt_kept(fd, 0, mem, back) + crypt_40(fds, 40, mem, back);
    snprintf(more, sizeof(more), "error %d", bad);
    result("encrypted reads after the reset", !bad, more);
    fsync(fd);
}

struct speed_job {
    pthread_t thread;
    int fd, write;
    off_t start;
    int bad;
};

#define SPEED_LEN (1024 * 1024)
#define SPEED_JOBS 4
#define SPEED_MIB 32    /* per job and pass */

static void *speed_main(void *arg)
{
    struct speed_job *j = arg;
    uint8_t *buf;

    if (posix_memalign((void **)&buf, BS, SPEED_LEN)) {
        j->bad = 1;
        return NULL;
    }
    memset(buf, 0x5a, SPEED_LEN);
    for (int pass = 0; pass < 4; pass++) {
        for (int i = 0; i < SPEED_MIB; i++) {
            off_t at = j->start + (off_t)i * SPEED_LEN;

            j->bad += (j->write ? pwrite(j->fd, buf, SPEED_LEN, at) :
                                  pread(j->fd, buf, SPEED_LEN, at)) != SPEED_LEN;
        }
    }
    free(buf);
    return NULL;
}

static double speed(int fd, int write)
{
    struct speed_job j[SPEED_JOBS];
    double t = now();
    int bad = 0;

    for (int i = 0; i < SPEED_JOBS; i++) {
        j[i] = (struct speed_job){ .fd = fd, .write = write,
                                   .start = (off_t)i * SPEED_MIB * SPEED_LEN };
        pthread_create(&j[i].thread, NULL, speed_main, &j[i]);
    }
    for (int i = 0; i < SPEED_JOBS; i++) {
        pthread_join(j[i].thread, NULL);
        bad += j[i].bad;
    }
    return bad ? 0 : SPEED_JOBS * SPEED_MIB * 4 / (now() - t);
}

/* the plain unit and one with a key. DEVICE_OPTS=crypto-slots=0: the CPU encrypts */
static void test_crypt_speed(void)
{
    int lu = open_lu(0, O_RDWR), fd = crypt_open(lu, 0);
    char more[160], slots[16];
    double w[2], r[2];

    if (read_text("/sys/class/block/sda/queue/crypto/num_keyslots", slots, sizeof(slots))) {
        strcpy(slots, "no");
    }
    for (int i = 0; i < 2; i++) {
        w[i] = speed(i ? fd : lu, 1);
        r[i] = speed(i ? fd : lu, 0);
    }
    snprintf(more, sizeof(more), "%s key slots; MiB/s write, read: plain %.0f, %.0f, "
             "encrypted %.0f, %.0f", slots, w[0], r[0], w[1], r[1]);
    result("speed", w[1] > 0 && r[1] > 0, more);
}
