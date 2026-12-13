/*
 * Writes a downloaded image to a partition. Images larger than max-download-size arrive in
 * Android's sparse format (system/core/libsparse/sparse_format.h), in several downloads; each
 * one says where its data goes, so each is written as it comes.
 *
 * The Exynos850 LK does the same job in lib/fastboot/decompress_ext4.c.
 */
#include <lib/fastboot.h>

#include <lk/err.h>
#include <part.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SPARSE_HEADER_MAGIC     0xed26ff3a
#define CHUNK_TYPE_RAW          0xCAC1
#define CHUNK_TYPE_FILL         0xCAC2
#define CHUNK_TYPE_DONT_CARE    0xCAC3
#define CHUNK_TYPE_CRC32        0xCAC4

struct sparse_header {
    uint32_t magic;
    uint16_t major_version;
    uint16_t minor_version;
    uint16_t file_hdr_sz;
    uint16_t chunk_hdr_sz;
    uint32_t blk_sz;
    uint32_t total_blks;
    uint32_t total_chunks;
    uint32_t image_checksum;
} __PACKED;

struct chunk_header {
    uint16_t chunk_type;
    uint16_t reserved1;
    uint32_t chunk_sz;      /* blocks in the output image */
    uint32_t total_sz;      /* bytes in the input, header included */
} __PACKED;

#define FILL_BUF_SIZE   (1024 * 1024)

static const char *write_fill(void *part, uint64_t offset, uint64_t len, uint32_t pattern) {
    uint32_t *buf = malloc(FILL_BUF_SIZE);

    if (!buf) {
        return "out of memory";
    }
    for (size_t i = 0; i < FILL_BUF_SIZE / sizeof(uint32_t); i++) {
        buf[i] = pattern;
    }
    while (len) {
        const uint64_t n = MIN(len, (uint64_t)FILL_BUF_SIZE);

        if (part_write_partial(part, buf, offset, n)) {
            free(buf);
            return "failed to flash partition";
        }
        offset += n;
        len -= n;
    }
    free(buf);
    return NULL;
}

const char *fastboot_write_image(void *part, const void *image, uint64_t size) {
    const uint64_t part_size = part_get_size_in_bytes(part);
    const struct sparse_header *sh = image;

    if (size < sizeof(*sh) || sh->magic != SPARSE_HEADER_MAGIC) {
        /* raw image */
        if (size > part_size) {
            return "image too large for partition";
        }
        return part_write_partial(part, image, 0, size) ? "failed to flash partition" : NULL;
    }

    if (sh->major_version != 1 || sh->file_hdr_sz < sizeof(*sh) ||
        sh->chunk_hdr_sz < sizeof(struct chunk_header) || sh->blk_sz == 0) {
        return "unsupported sparse image";
    }
    if ((uint64_t)sh->total_blks * sh->blk_sz > part_size) {
        return "image too large for partition";
    }

    const uint8_t *p = (const uint8_t *)image + sh->file_hdr_sz;
    const uint8_t *end = (const uint8_t *)image + size;
    uint64_t out = 0;

    for (uint32_t i = 0; i < sh->total_chunks; i++) {
        const struct chunk_header *ch = (const void *)p;

        if (p + sh->chunk_hdr_sz > end || ch->total_sz < sh->chunk_hdr_sz ||
            ch->total_sz > (uint64_t)(end - p)) {
            return "truncated sparse image";
        }

        const uint8_t *data = p + sh->chunk_hdr_sz;
        const uint64_t data_len = ch->total_sz - sh->chunk_hdr_sz;
        const uint64_t out_len = (uint64_t)ch->chunk_sz * sh->blk_sz;
        const char *err = NULL;

        if (out + out_len > part_size) {
            return "sparse image runs past the partition";
        }

        switch (ch->chunk_type) {
            case CHUNK_TYPE_RAW:
                if (data_len != out_len) {
                    return "bad raw chunk";
                }
                if (part_write_partial(part, data, out, out_len)) {
                    err = "failed to flash partition";
                }
                out += out_len;
                break;
            case CHUNK_TYPE_FILL:
                if (data_len != sizeof(uint32_t)) {
                    return "bad fill chunk";
                }
                uint32_t pattern;
                memcpy(&pattern, data, sizeof(pattern));
                err = write_fill(part, out, out_len, pattern);
                out += out_len;
                break;
            case CHUNK_TYPE_DONT_CARE:
                out += out_len;
                break;
            case CHUNK_TYPE_CRC32:
                break;
            default:
                return "unknown sparse chunk";
        }
        if (err) {
            return err;
        }
        p += ch->total_sz;
    }
    return NULL;
}
