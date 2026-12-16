/*
 * What libavb asks the bootloader for (AvbOps): partition I/O, the trusted key, rollback
 * indexes and the lock state.
 *
 * The Exynos850 LK has the same file under platform/exynos3830/security. There the key comes
 * from keystorage through an SMC, and the lock state and rollback indexes live in RPMB. This
 * machine has neither yet: the key is compiled in and the rollback indexes are not stored.
 */
#include <boot.h>

#include <libavb/libavb.h>
#include <part.h>
#include <stdio.h>
#include <string.h>
#include <target/board.h>
#include <target/boot_layout.h>

#include "avb_root_pubkey.h"

/* Images load_boot_images() already holds in memory, so they are hashed where they are used. */
static struct preloaded {
    char name[40];              /* full partition name, e.g. "boot_a" */
    unsigned long base;         /* physical */
    uint64_t loaded;
    uint64_t max;
} preloaded[6];
static unsigned int preloaded_count;

void avb_preload_reset(void) {
    preloaded_count = 0;
}

void avb_preload_add(const char *part_name, unsigned long base, uint64_t loaded, uint64_t max) {
    if (preloaded_count < countof(preloaded)) {
        struct preloaded *p = &preloaded[preloaded_count++];

        strlcpy(p->name, part_name, sizeof(p->name));
        p->base = base;
        p->loaded = loaded;
        p->max = max;
    }
}

static AvbIOResult read_from_partition(AvbOps *ops, const char *partition, int64_t offset,
                                       size_t num_bytes, void *buffer, size_t *out_num_read) {
    void *part = part_get(partition);

    if (!part) {
        return AVB_IO_RESULT_ERROR_NO_SUCH_PARTITION;
    }

    const uint64_t size = part_get_size_in_bytes(part);

    if (offset < 0) {                   /* counted from the end of the partition */
        if ((uint64_t)(-offset) > size) {
            return AVB_IO_RESULT_ERROR_RANGE_OUTSIDE_PARTITION;
        }
        offset += size;
    }
    if ((uint64_t)offset > size) {
        return AVB_IO_RESULT_ERROR_RANGE_OUTSIDE_PARTITION;
    }
    if (num_bytes > size - offset) {
        num_bytes = size - offset;
    }

    if (part_read_partial(part, buffer, offset, num_bytes)) {
        return AVB_IO_RESULT_ERROR_IO;
    }
    *out_num_read = num_bytes;
    return AVB_IO_RESULT_OK;
}

static AvbIOResult get_preloaded_partition(AvbOps *ops, const char *partition, size_t num_bytes,
                                           uint8_t **out_pointer,
                                           size_t *out_num_bytes_preloaded) {
    *out_pointer = NULL;
    *out_num_bytes_preloaded = 0;

    for (unsigned int i = 0; i < preloaded_count; i++) {
        struct preloaded *p = &preloaded[i];

        if (strcmp(p->name, partition) != 0) {
            continue;
        }
        if (num_bytes > p->max) {
            return AVB_IO_RESULT_OK;    /* does not fit: libavb reads it itself */
        }
        if (num_bytes > p->loaded) {
            /* the signed image is longer than what the boot image header accounts for */
            void *part = part_get(partition);
            uint8_t *rest = (uint8_t *)boot_phys_to_virt(p->base) + p->loaded;

            if (!part || part_read_partial(part, rest, p->loaded, num_bytes - p->loaded)) {
                return AVB_IO_RESULT_ERROR_IO;
            }
            p->loaded = num_bytes;
        }
        *out_pointer = boot_phys_to_virt(p->base);
        *out_num_bytes_preloaded = num_bytes;
        return AVB_IO_RESULT_OK;
    }
    return AVB_IO_RESULT_OK;
}

static AvbIOResult validate_vbmeta_public_key(AvbOps *ops, const uint8_t *public_key_data,
                                              size_t public_key_length,
                                              const uint8_t *public_key_metadata,
                                              size_t public_key_metadata_length,
                                              bool *out_is_trusted) {
    *out_is_trusted = public_key_length == sizeof(avb_root_pubkey) &&
                      memcmp(public_key_data, avb_root_pubkey, sizeof(avb_root_pubkey)) == 0;
    return AVB_IO_RESULT_OK;
}

static AvbIOResult read_rollback_index(AvbOps *ops, size_t rollback_index_location,
                                       uint64_t *out_rollback_index) {
    /* No tamper-evident storage yet: every image version is accepted. */
    *out_rollback_index = 0;
    return AVB_IO_RESULT_OK;
}

static AvbIOResult write_rollback_index(AvbOps *ops, size_t rollback_index_location,
                                        uint64_t rollback_index) {
    return AVB_IO_RESULT_OK;
}

static AvbIOResult read_is_device_unlocked(AvbOps *ops, bool *out_is_unlocked) {
    *out_is_unlocked = !get_lock_state();
    return AVB_IO_RESULT_OK;
}

static AvbIOResult get_unique_guid_for_partition(AvbOps *ops, const char *partition,
                                                 char *guid_buf, size_t guid_buf_size) {
    void *part = part_get(partition);

    if (!part) {
        return AVB_IO_RESULT_ERROR_NO_SUCH_PARTITION;
    }

    /* the first three fields of a GUID are stored little endian */
    const uint8_t *g = part_get_guid(part);

    snprintf(guid_buf, guid_buf_size,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             g[3], g[2], g[1], g[0], g[5], g[4], g[7], g[6], g[8], g[9],
             g[10], g[11], g[12], g[13], g[14], g[15]);
    return AVB_IO_RESULT_OK;
}

static AvbIOResult get_size_of_partition(AvbOps *ops, const char *partition,
                                         uint64_t *out_size_num_bytes) {
    void *part = part_get(partition);

    if (!part) {
        return AVB_IO_RESULT_ERROR_NO_SUCH_PARTITION;
    }
    *out_size_num_bytes = part_get_size_in_bytes(part);
    return AVB_IO_RESULT_OK;
}

AvbOps boot_avb_ops = {
    .read_from_partition = read_from_partition,
    .get_preloaded_partition = get_preloaded_partition,
    .validate_vbmeta_public_key = validate_vbmeta_public_key,
    .read_rollback_index = read_rollback_index,
    .write_rollback_index = write_rollback_index,
    .read_is_device_unlocked = read_is_device_unlocked,
    .get_unique_guid_for_partition = get_unique_guid_for_partition,
    .get_size_of_partition = get_size_of_partition,
};
