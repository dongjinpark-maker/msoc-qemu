/*
 * The kernel's interfaces for hardware-wrapped keys, one call per command, for
 * tests/fmp/fmp_kw_device_test.py. Runs as root on a msoc device.
 *
 *   generate <disk>              BLKCRYPTOGENERATEKEY   -> key wrapped for storage
 *   import <disk> <key>          BLKCRYPTOIMPORTKEY     -> the same
 *   prepare <disk> <key>         BLKCRYPTOPREPAREKEY    -> key wrapped for this boot
 *   addkey <dir> <key>           FS_IOC_ADD_ENCRYPTION_KEY -> identifier
 *   encfile <dir> <identifier>   new directory with that key: write a file, read it from the disk
 *   rmkey <dir> <identifier>     FS_IOC_REMOVE_ENCRYPTION_KEY
 *   dmwrite, dmread <disk> <key> <block>   a dm-default-key device over the disk: 64 blocks
 * Keys are in hex. Prints "ok [hex]" or "error <errno>".
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include "../../src/kernel/common/include/uapi/linux/blk-crypto.h"
#include "../../src/kernel/common/include/uapi/linux/fscrypt.h"
#define _LINUX_FSCRYPT_H    /* linux/fs.h: not the older one of the C library */
#include <linux/dm-ioctl.h>
#include <linux/fs.h>
#include <linux/types.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#define BS 4096
#define BLOCKS 64

static uint8_t buf[256];
static size_t len;

static void hex(const char *s)
{
    for (len = 0; len < sizeof(buf) && sscanf(s + len * 2, "%2hhx", &buf[len]) == 1; len++) {
    }
}

static int done(int failed, const void *p, size_t n)
{
    if (failed) {
        printf("error %d\n", errno);
        return 1;
    }
    printf("ok ");
    for (size_t i = 0; i < n; i++) {
        printf("%02x", ((const uint8_t *)p)[i]);
    }
    printf("\n");
    return 0;
}

static int blk_key(const char *cmd, const char *disk)
{
    uint8_t out[256];
    int fd = open(disk, O_RDONLY), rc;
    uint64_t n;

    if (*cmd == 'g') {
        struct blk_crypto_generate_key_arg a = {
            .lt_key_ptr = (uintptr_t)out, .lt_key_size = sizeof(out) };
        rc = ioctl(fd, BLKCRYPTOGENERATEKEY, &a);
        n = a.lt_key_size;
    } else if (*cmd == 'i') {
        struct blk_crypto_import_key_arg a = {
            .raw_key_ptr = (uintptr_t)buf, .raw_key_size = len,
            .lt_key_ptr = (uintptr_t)out, .lt_key_size = sizeof(out) };
        rc = ioctl(fd, BLKCRYPTOIMPORTKEY, &a);
        n = a.lt_key_size;
    } else {
        struct blk_crypto_prepare_key_arg a = {
            .lt_key_ptr = (uintptr_t)buf, .lt_key_size = len,
            .eph_key_ptr = (uintptr_t)out, .eph_key_size = sizeof(out) };
        rc = ioctl(fd, BLKCRYPTOPREPAREKEY, &a);
        n = a.eph_key_size;
    }
    return done(rc, out, n);
}

static int add_key(const char *dir)
{
    struct fscrypt_add_key_arg *a = calloc(1, sizeof(*a) + sizeof(buf));

    a->key_spec.type = FSCRYPT_KEY_SPEC_TYPE_IDENTIFIER;
    a->raw_size = len;
    a->flags = FSCRYPT_ADD_KEY_FLAG_HW_WRAPPED;
    memcpy(a->raw, buf, len);
    return done(ioctl(open(dir, O_RDONLY), FS_IOC_ADD_ENCRYPTION_KEY, a),
                a->key_spec.u.identifier, FSCRYPT_KEY_IDENTIFIER_SIZE);
}

static int remove_key(const char *dir)
{
    struct fscrypt_remove_key_arg a = { .key_spec.type = FSCRYPT_KEY_SPEC_TYPE_IDENTIFIER };

    memcpy(a.key_spec.u.identifier, buf, FSCRYPT_KEY_IDENTIFIER_SIZE);
    return done(ioctl(open(dir, O_RDONLY), FS_IOC_REMOVE_ENCRYPTION_KEY, &a),
                &a.removal_status_flags, 4);
}

static void pattern(uint8_t *p)
{
    for (int i = 0; i < BLOCKS * BS; i++) {
        p[i] = i / BS * 31 + i * 7 + (i >> 8);
    }
}

/* the policy that Android's "inlinecrypt_optimized" gives */
static int enc_file(const char *dir)
{
    struct fscrypt_policy_v2 p = {
        .version = FSCRYPT_POLICY_V2,
        .contents_encryption_mode = FSCRYPT_MODE_AES_256_XTS,
        .filenames_encryption_mode = FSCRYPT_MODE_AES_256_HCTR2,
        .flags = FSCRYPT_POLICY_FLAGS_PAD_16 | FSCRYPT_POLICY_FLAG_IV_INO_LBLK_64 };
    uint8_t *want, *got;
    char file[256];
    int d, fd;

    memcpy(p.master_key_identifier, buf, FSCRYPT_KEY_IDENTIFIER_SIZE);
    if (posix_memalign((void **)&want, BS, BLOCKS * BS) ||
        posix_memalign((void **)&got, BS, BLOCKS * BS)) {
        return 1;
    }
    pattern(want);
    d = mkdir(dir, 0700) ? -1 : open(dir, O_RDONLY);
    if (d < 0 || ioctl(d, FS_IOC_SET_ENCRYPTION_POLICY, &p)) {
        return done(1, NULL, 0);
    }
    snprintf(file, sizeof(file), "%s/file", dir);
    fd = open(file, O_CREAT | O_RDWR, 0600);
    if (fd < 0 || write(fd, want, BLOCKS * BS) != BLOCKS * BS || fsync(fd)) {
        return done(1, NULL, 0);
    }
    close(fd);
    fd = open(file, O_RDONLY | O_DIRECT);
    if (fd < 0 || read(fd, got, BLOCKS * BS) != BLOCKS * BS) {
        return done(1, NULL, 0);
    }
    errno = EILSEQ;
    d = done(memcmp(want, got, BLOCKS * BS), NULL, 0);
    unlink(file);
    rmdir(dir);
    return d;
}

static int dm(int ctl, unsigned long cmd, void *arg, size_t size, unsigned flags)
{
    struct dm_ioctl *io = arg;

    memset(io, 0, sizeof(*io));
    io->version[0] = DM_VERSION_MAJOR;
    io->data_size = size;
    io->data_start = sizeof(*io);
    io->flags = flags;
    strcpy(io->name, "fmp_kw_test");
    if (cmd == DM_TABLE_LOAD) {
        io->target_count = 1;
    }
    return ioctl(ctl, cmd, io);
}

static int dm_io(const char *cmd, const char *disk, long block)
{
    struct { struct dm_ioctl io; struct dm_target_spec spec; char params[1024]; } d = {};
    int ctl = open("/dev/device-mapper", O_RDWR), lu = open(disk, O_RDONLY), fd = -1, err = 0;
    const char *node = "/dev/fmp_kw_test.dm";
    char key[2 * sizeof(buf) + 1] = "";
    uint8_t *want, *got;
    struct stat st;
    uint64_t size;
    ssize_t n;

    if (posix_memalign((void **)&want, BS, BLOCKS * BS) ||
        posix_memalign((void **)&got, BS, BLOCKS * BS)) {
        return 1;
    }
    pattern(want);
    for (size_t i = 0; i < len; i++) {
        sprintf(key + i * 2, "%02x", buf[i]);
    }
    if (ctl < 0 || lu < 0 || fstat(lu, &st) || ioctl(lu, BLKGETSIZE64, &size) ||
        dm(ctl, DM_DEV_CREATE, &d, sizeof(d.io), 0)) {
        return done(1, NULL, 0);
    }
    d.spec.length = size / 512;
    strcpy(d.spec.target_type, "default-key");
    snprintf(d.params, sizeof(d.params), "aes-xts-plain64 %s 0 %u:%u 0 4 allow_discards "
             "sector_size:4096 iv_large_sectors wrappedkey_v0", key, major(st.st_rdev),
             minor(st.st_rdev));
    if (dm(ctl, DM_TABLE_LOAD, &d, sizeof(d), 0) || dm(ctl, DM_DEV_SUSPEND, &d, sizeof(d.io), 0)) {
        err = errno;
    } else {
        unlink(node);
        mknod(node, S_IFBLK | 0600, makedev(major(d.io.dev), minor(d.io.dev)));
        fd = open(node, O_RDWR | O_DIRECT);
        errno = 0;
        if (cmd[2] == 'w') {
            n = pwrite(fd, want, BLOCKS * BS, block * BS);
            err = n == BLOCKS * BS && !fsync(fd) ? 0 : errno ? errno : EIO;
        } else {
            n = pread(fd, got, BLOCKS * BS, block * BS);
            err = n != BLOCKS * BS ? (errno ? errno : EIO) :
                  memcmp(want, got, BLOCKS * BS) ? EILSEQ : 0;
        }
        close(fd);
        unlink(node);
    }
    dm(ctl, DM_DEV_REMOVE, &d, sizeof(d.io), 0);
    errno = err;
    return done(err, NULL, 0);
}

int main(int argc, char **argv)
{
    const char *c = argc > 2 ? argv[1] : "";

    hex(argc > 3 ? argv[3] : "");
    if (!strcmp(c, "generate") || !strcmp(c, "import") || !strcmp(c, "prepare")) {
        return blk_key(c, argv[2]);
    } else if (!strcmp(c, "addkey")) {
        return add_key(argv[2]);
    } else if (!strcmp(c, "rmkey")) {
        return remove_key(argv[2]);
    } else if (!strcmp(c, "encfile")) {
        return enc_file(argv[2]);
    } else if (!strncmp(c, "dm", 2) && argc > 4) {
        return dm_io(c, argv[2], atol(argv[4]));
    }
    fprintf(stderr, "see the head of tests/fmp/fmp_kw_test.c\n");
    return 2;
}
