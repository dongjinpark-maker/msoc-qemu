/*
 * RPMB part of the UFS test: message data frames through the SCSI generic device of the
 * well-known unit "RPMB", the way Android's storageproxyd sends them. The frames and their
 * HMAC-SHA-256 are made here, on their own, not with code of the model.
 */
#include <scsi/sg.h>

#define F_KEY       0x0001
#define F_COUNTER   0x0002
#define F_WRITE     0x0003
#define F_READ      0x0004
#define F_RESULT    0x0005

struct frame {
    uint8_t stuff[196], mac[32], data[256], nonce[16], counter[4], addr[2], count[2], result[2],
            type[2];
};

struct sha256 {
    uint32_t h[8];
    uint64_t len;
    uint8_t buf[64];
};

static uint32_t ror(uint32_t x, int n)
{
    return x >> n | x << (32 - n);
}

static void sha256_block(struct sha256 *s, const uint8_t *p)
{
    static const uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
        0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
        0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
        0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
        0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
        0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2 };
    uint32_t w[64], v[8];

    for (int i = 0; i < 64; i++) {
        w[i] = i < 16 ? (uint32_t)p[i * 4] << 24 | p[i * 4 + 1] << 16 | p[i * 4 + 2] << 8 |
                        p[i * 4 + 3]
                      : w[i - 16] + w[i - 7] +
                        (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3) +
                        (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10);
    }
    memcpy(v, s->h, sizeof(v));
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = v[7] + (ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25)) +
                      ((v[4] & v[5]) ^ (~v[4] & v[6])) + k[i] + w[i];
        uint32_t t2 = (ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22)) +
                      ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));

        memmove(v + 1, v, 7 * sizeof(v[0]));
        v[4] += t1;
        v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) {
        s->h[i] += v[i];
    }
}

static void sha256_add(struct sha256 *s, const void *data, size_t n)
{
    const uint8_t *p = data;

    while (n--) {
        s->buf[s->len++ % 64] = *p++;
        if (s->len % 64 == 0) {
            sha256_block(s, s->buf);
        }
    }
}

static void sha256_start(struct sha256 *s)
{
    static const uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f,
                                   0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };

    memset(s, 0, sizeof(*s));
    memcpy(s->h, h, sizeof(h));
}

static void sha256_end(struct sha256 *s, uint8_t *out)
{
    uint64_t bits = s->len * 8;
    uint8_t b = 0x80;

    do {
        sha256_add(s, &b, 1);
        b = 0;
    } while (s->len % 64 != 56);
    for (int i = 0; i < 8; i++) {
        b = bits >> (56 - 8 * i);
        sha256_add(s, &b, 1);
    }
    for (int i = 0; i < 32; i++) {
        out[i] = s->h[i / 4] >> (24 - 8 * (i % 4));
    }
}

static void frames_mac(const uint8_t *key, const struct frame *f, int n, uint8_t *mac)
{
    uint8_t pad[64];
    struct sha256 s;

    memset(pad, 0x36, sizeof(pad));
    for (int i = 0; i < 32; i++) {
        pad[i] ^= key[i];
    }
    sha256_start(&s);
    sha256_add(&s, pad, sizeof(pad));
    for (int i = 0; i < n; i++) {
        sha256_add(&s, f[i].data, 284);
    }
    sha256_end(&s, mac);
    for (int i = 0; i < 64; i++) {
        pad[i] ^= 0x36 ^ 0x5c;
    }
    sha256_start(&s);
    sha256_add(&s, pad, sizeof(pad));
    sha256_add(&s, mac, 32);
    sha256_end(&s, mac);
}

static const uint8_t rpmb_key[32] = "the key of the RPMB test, 32 byt";
static int rpmb_fd = -1;

static unsigned be16(const uint8_t *p)
{
    return p[0] << 8 | p[1];
}

static unsigned be32(const uint8_t *p)
{
    return (unsigned)be16(p) << 16 | be16(p + 2);
}

/* the unit's address is 0:0:0:49476 (0xc144); returns the sg device's descriptor */
static int open_rpmb(void)
{
    char dev[32];
    unsigned major, minor;
    struct dirent *e;
    DIR *d = opendir("/sys/class/scsi_device/0:0:0:49476/device/scsi_generic");

    while (d && (e = readdir(d))) {
        char path[160];

        snprintf(path, sizeof(path), "/sys/class/scsi_generic/%.50s/dev", e->d_name);
        if (e->d_name[0] != '.' && !read_text(path, dev, sizeof(dev)) &&
            sscanf(dev, "%u:%u", &major, &minor) == 2) {
            mknod("/dev/rpmb", S_IFCHR | 0600, makedev(major, minor));
            closedir(d);
            return open("/dev/rpmb", O_RDWR);
        }
    }
    if (d) {
        closedir(d);
    }
    return -1;
}

/* SECURITY PROTOCOL OUT or IN: returns the sense key, 0 if all went well, -1 */
static int sec_proto_ex(int in, void *buf, int bytes, uint8_t proto, uint16_t specific)
{
    uint8_t cdb[12] = { in ? 0xa2 : 0xb5, proto, specific >> 8, specific, 0, 0, bytes >> 24,
                        bytes >> 16, bytes >> 8, bytes };
    uint8_t sense[32] = {};
    sg_io_hdr_t h = {
        .interface_id = 'S', .dxfer_direction = in ? SG_DXFER_FROM_DEV : SG_DXFER_TO_DEV,
        .cmd_len = sizeof(cdb), .mx_sb_len = sizeof(sense), .dxfer_len = bytes, .dxferp = buf,
        .cmdp = cdb, .sbp = sense, .timeout = 20000,
    };

    if (ioctl(rpmb_fd, SG_IO, &h) < 0) {
        return -1;
    }
    if (h.status) {
        return (sense[0] & 0x7f) >= 0x72 ? sense[1] & 0xf : sense[2] & 0xf;
    }
    return h.host_status || h.driver_status ? -1 : 0;
}

static int sec_proto(int in, struct frame *f, int n)
{
    int r = sec_proto_ex(in, f, n * sizeof(*f), 0xec, 1);

    return r == 6 ? sec_proto_ex(in, f, n * sizeof(*f), 0xec, 1) : r;    /* unit attention */
}

/*
 * One operation. req has n_out frames, res gets n_in. Returns the result field of the
 * answer, or a value above 0xffff: 0x1xxxx SCSI, 0x20000 wrong type, 0x30000 wrong nonce,
 * 0x40000 wrong MAC.
 */
static unsigned rpmb_op(struct frame *req, int n_out, struct frame *res, int n_in)
{
    unsigned type = be16(req->type);
    uint8_t mac[32];
    int r = sec_proto(0, req, n_out);

    if (!r && (type == F_WRITE || type == F_KEY)) {
        struct frame q = { .type = { 0, F_RESULT } };

        r = sec_proto(0, &q, 1);
    }
    memset(res, 0xee, n_in * sizeof(*res));
    if (!r) {
        r = sec_proto(1, res, n_in);
    }
    if (r) {
        return 0x10000 | (r & 0xffff);
    }
    for (int i = 0; i < n_in; i++) {
        if (be16(res[i].type) != type << 8) {
            return 0x20000;
        }
        if ((type == F_READ || type == F_COUNTER) && be16(res[i].result) != 7 &&
            memcmp(res[i].nonce, req->nonce, 16)) {
            return 0x30000;
        }
    }
    frames_mac(rpmb_key, res, n_in, mac);
    if (type != F_KEY && be16(res->result) != 7 && memcmp(mac, res[n_in - 1].mac, 32)) {
        return 0x40000;
    }
    return be16(res->result);
}

static struct frame rq[64], rs[64];

static unsigned rpmb_counter(void)
{
    memset(rq, 0, sizeof(rq[0]));
    memset(rq->nonce, 0x41 + rand() % 26, 16);
    rq->type[1] = F_COUNTER;
    return rpmb_op(rq, 1, rs, 1) ? ~0u : be32(rs->counter);
}

/* fills rq with an authenticated write of n blocks of the pattern */
static void rpmb_write_req(unsigned addr, int n, unsigned counter, int pattern)
{
    memset(rq, 0, n * sizeof(rq[0]));
    for (int i = 0; i < n; i++) {
        memset(rq[i].data, pattern + i, sizeof(rq[i].data));
        rq[i].counter[0] = counter >> 24;
        rq[i].counter[1] = counter >> 16;
        rq[i].counter[2] = counter >> 8;
        rq[i].counter[3] = counter;
        rq[i].addr[0] = addr >> 8;
        rq[i].addr[1] = addr;
        rq[i].count[1] = n;
        rq[i].type[1] = F_WRITE;
    }
    frames_mac(rpmb_key, rq, n, rq[n - 1].mac);
}

/* reads n blocks and compares them with the pattern: 0, the result field, or 0x50000 */
static unsigned rpmb_read(unsigned addr, int n, int pattern)
{
    unsigned r;

    memset(rq, 0, sizeof(rq[0]));
    memset(rq->nonce, 0x61 + rand() % 26, 16);
    rq->addr[0] = addr >> 8;
    rq->addr[1] = addr;
    rq->count[1] = n;
    rq->type[1] = F_READ;
    r = rpmb_op(rq, 1, rs, n);
    for (int i = 0; !r && i < n; i++) {
        for (int j = 0; j < 256; j++) {
            r |= rs[i].data[j] != (uint8_t)(pattern + i) ? 0x50000 : 0;
        }
    }
    return r;
}

static void expect(const char *what, unsigned got, unsigned want)
{
    char more[64];

    snprintf(more, sizeof(more), "0x%x%s", got, got == want ? "" : " (wrong)");
    result(what, got == want, more);
}

static int rpmb_start(void)
{
    if (rpmb_fd < 0) {
        rpmb_fd = open_rpmb();
    }
    result("rpmb: sg device of the unit", rpmb_fd >= 0, "");
    return rpmb_fd >= 0;
}

/* on a device whose key has not been programmed */
static void test_rpmb(void)
{
    struct sha256 s;
    uint8_t mac[32];

    sha256_start(&s);
    sha256_add(&s, "abc", 3);
    sha256_end(&s, mac);
    expect("rpmb: SHA-256 of this test (FIPS 180 example)", be32(mac), 0xba7816bf);
    if (!rpmb_start()) {
        return;
    }
    memset(rq, 0, sizeof(rq[0]));
    rq->type[1] = F_COUNTER;
    expect("rpmb: counter without a key", rpmb_op(rq, 1, rs, 1), 7);
    memset(rq, 0, sizeof(rq[0]));
    rq->type[1] = F_KEY;
    memcpy(rq->mac, rpmb_key, 32);
    expect("rpmb: program the key", rpmb_op(rq, 1, rs, 1), 0);
    memset(rq->mac, 1, 32);
    expect("rpmb: program another key", rpmb_op(rq, 1, rs, 1), 5);
    expect("rpmb: counter", rpmb_counter(), 0);

    rpmb_write_req(10, 2, 0, 0x30);
    expect("rpmb: write of 2 blocks", rpmb_op(rq, 2, rs, 1), 0);
    expect("rpmb: counter in the answer", be32(rs->counter), 1);
    expect("rpmb: the 2 blocks read back", rpmb_read(10, 2, 0x30), 0);
    rpmb_write_req(10, 2, 0, 0x50);
    expect("rpmb: write with the counter of the last one", rpmb_op(rq, 2, rs, 1), 3);
    rpmb_write_req(10, 2, 1, 0x50);
    rq[0].data[0] ^= 1;
    expect("rpmb: write with changed data", rpmb_op(rq, 2, rs, 1), 2);
    expect("rpmb: counter after the refused writes", rpmb_counter(), 1);
    expect("rpmb: the blocks are unchanged", rpmb_read(10, 2, 0x30), 0);
    rpmb_write_req(10, 2, 1, 0x50);
    expect("rpmb: block count 2, one frame sent", rpmb_op(rq, 1, rs, 1), 1);
    rpmb_write_req(65472, 64, 1, 0x70);
    expect("rpmb: write of 64 blocks at the end", rpmb_op(rq, 64, rs, 1), 0);
    expect("rpmb: the 64 blocks read back", rpmb_read(65472, 64, 0x70), 0);
    rpmb_write_req(65535, 2, 2, 0x30);
    expect("rpmb: write beyond the end", rpmb_op(rq, 2, rs, 1), 4);
    expect("rpmb: read beyond the end", rpmb_read(65535, 2, 0), 4);
    expect("rpmb: region 1 (sense key)", sec_proto_ex(1, rs, 512, 0xec, 0x101), 5);
    expect("rpmb: length that is no frame (sense key)", sec_proto_ex(1, rs, 256, 0xec, 1), 5);
}

/* on the device of test_rpmb, after a restart */
static void test_rpmb_kept(void)
{
    if (!rpmb_start()) {
        return;
    }
    expect("rpmb: counter after the restart", rpmb_counter(), 2);
    expect("rpmb: data after the restart", rpmb_read(10, 2, 0x30), 0);
    memset(rq, 0, sizeof(rq[0]));
    rq->type[1] = F_KEY;
    expect("rpmb: program a key after the restart", rpmb_op(rq, 1, rs, 1), 5);
}
