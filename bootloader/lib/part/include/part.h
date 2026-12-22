/*
 * Partition access by GPT name.
 *
 * The calls have the names and meaning of the part_* API in the Exynos850 LK (lib/gpt),
 * so that code ported from there reads the same. The implementation is new and sits on
 * upstream LK's block I/O layer; it looks at every disk the platform found.
 */
#pragma once

#include <lk/compiler.h>
#include <stdint.h>
#include <sys/types.h>

__BEGIN_CDECLS

/* Scan the disks for GPTs. Safe to call more than once. Returns the number of partitions. */
int part_init(void);

/* Returns a handle, or NULL when there is no such partition. */
void *part_get(const char *name);

/* Same, for the partition of the current A/B slot ("boot" -> "boot_a"). */
void *part_get_ab(const char *name);

const char *part_get_name(void *part);
uint64_t part_get_size_in_bytes(void *part);

/* Name of the block device the partition is on: "virtio<n>" or "ufs<unit>". */
const char *part_get_disk(void *part);

/* The partition's unique GUID as 16 raw bytes (on-disk order). */
const uint8_t *part_get_guid(void *part);

/* Whole partition. Returns 0 on success. */
int part_read(void *part, void *buf);
int part_write(void *part, const void *buf);

/* A byte range of the partition. Returns 0 on success. */
int part_read_partial(void *part, void *buf, uint64_t offset, uint64_t size);
int part_write_partial(void *part, const void *buf, uint64_t offset, uint64_t size);

__END_CDECLS
