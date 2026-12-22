/*
 * Partition access by GPT name on top of lib/bio. See include/part.h.
 */
#include <part.h>

#include <lib/bio.h>
#include <lib/console.h>
#include <lk/err.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <target/ab_update.h>

#define MAX_DISKS       8
#define MAX_PARTS       96
#define GPT_NAME_CHARS  36

struct part_entry {
    char name[GPT_NAME_CHARS + 1];
    uint8_t guid[16];
    bdev_t *dev;
    uint64_t start;     /* bytes from the start of the disk */
    uint64_t size;      /* bytes */
};

static struct part_entry parts[MAX_PARTS];
static int part_count;
static int part_scanned;

static uint32_t rd32(const uint8_t *p) {
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p) {
    return rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static void scan_disk(const char *devname) {
    bdev_t *dev = bio_open(devname);
    if (!dev) {
        return;
    }

    const uint32_t bs = dev->block_size;
    uint8_t *hdr = malloc(bs);
    uint8_t *ent = NULL;
    int found = 0;

    if (!hdr || bio_read(dev, hdr, bs, bs) != (ssize_t)bs || memcmp(hdr, "EFI PART", 8) != 0) {
        goto out;
    }

    const uint64_t table_lba = rd64(hdr + 72);
    const uint32_t entries = rd32(hdr + 80);
    const uint32_t entry_size = rd32(hdr + 84);

    if (entry_size < 128 || entry_size > 512 || entries == 0 || entries > 1024) {
        printf("part: %s: unexpected GPT geometry (%u entries of %u bytes)\n", devname, entries,
               entry_size);
        goto out;
    }

    const size_t table_bytes = (size_t)entries * entry_size;
    ent = malloc(table_bytes);
    if (!ent || bio_read(dev, ent, table_lba * bs, table_bytes) != (ssize_t)table_bytes) {
        goto out;
    }

    for (uint32_t i = 0; i < entries && part_count < MAX_PARTS; i++) {
        const uint8_t *e = ent + (size_t)i * entry_size;
        static const uint8_t zero[16];

        if (memcmp(e, zero, sizeof(zero)) == 0) {
            continue;   /* unused entry */
        }

        struct part_entry *p = &parts[part_count];
        const uint64_t first = rd64(e + 32);
        const uint64_t last = rd64(e + 40);

        if (last < first) {
            continue;
        }

        /* GPT names are UTF-16LE; Android partition names are plain ASCII. */
        for (int c = 0; c < GPT_NAME_CHARS; c++) {
            const uint16_t ch = e[56 + 2 * c] | (e[57 + 2 * c] << 8);
            p->name[c] = (ch > 0 && ch < 0x7f) ? (char)ch : '\0';
            if (!ch) {
                break;
            }
        }
        p->name[GPT_NAME_CHARS] = '\0';
        memcpy(p->guid, e + 16, sizeof(p->guid));
        p->dev = dev;
        p->start = first * bs;
        p->size = (last - first + 1) * bs;
        part_count++;
        found++;
    }

out:
    free(ent);
    free(hdr);
    if (!found) {
        bio_close(dev);     /* disks with partitions stay open for the life of the bootloader */
    }
}

int part_init(void) {
    if (part_scanned) {
        return part_count;
    }
    part_scanned = 1;

    /* the first partition with a name wins: UFS before virtio */
    for (int i = 0; i < 2 * MAX_DISKS; i++) {
        char devname[16];

        snprintf(devname, sizeof(devname), "%s%d", i < MAX_DISKS ? "ufs" : "virtio",
                 i % MAX_DISKS);
        scan_disk(devname);
    }

    printf("part: %d partitions found\n", part_count);
    return part_count;
}

void *part_get(const char *name) {
    part_init();

    for (int i = 0; i < part_count; i++) {
        if (strcmp(parts[i].name, name) == 0) {
            return &parts[i];
        }
    }
    return NULL;
}

void *part_get_ab(const char *name) {
    char full[GPT_NAME_CHARS + 1];

    snprintf(full, sizeof(full), "%s%s", name, ab_current_slot() == AB_SLOT_B ? "_b" : "_a");
    return part_get(full);
}

const char *part_get_name(void *part) {
    return ((struct part_entry *)part)->name;
}

uint64_t part_get_size_in_bytes(void *part) {
    return ((struct part_entry *)part)->size;
}

const char *part_get_disk(void *part) {
    return ((struct part_entry *)part)->dev->name;
}

const uint8_t *part_get_guid(void *part) {
    return ((struct part_entry *)part)->guid;
}

int part_read_partial(void *part, void *buf, uint64_t offset, uint64_t size) {
    struct part_entry *p = part;

    if (offset > p->size || size > p->size - offset) {
        return ERR_OUT_OF_RANGE;
    }

    ssize_t got = bio_read(p->dev, buf, p->start + offset, size);
    return (got == (ssize_t)size) ? 0 : ERR_IO;
}

int part_write_partial(void *part, const void *buf, uint64_t offset, uint64_t size) {
    struct part_entry *p = part;

    if (offset > p->size || size > p->size - offset) {
        return ERR_OUT_OF_RANGE;
    }

    ssize_t put = bio_write(p->dev, buf, p->start + offset, size);
    return (put == (ssize_t)size) ? 0 : ERR_IO;
}

int part_read(void *part, void *buf) {
    return part_read_partial(part, buf, 0, part_get_size_in_bytes(part));
}

int part_write(void *part, const void *buf) {
    return part_write_partial(part, buf, 0, part_get_size_in_bytes(part));
}

static int cmd_part(int argc, const console_cmd_args *argv) {
    part_init();

    printf("%-28s %-8s %12s %12s\n", "name", "disk", "start", "size");
    for (int i = 0; i < part_count; i++) {
        printf("%-28s %-8s %#12llx %#12llx\n", parts[i].name, parts[i].dev->name,
               (unsigned long long)parts[i].start, (unsigned long long)parts[i].size);
    }
    return 0;
}

STATIC_COMMAND_START
STATIC_COMMAND("part", "list GPT partitions on all disks", &cmd_part)
STATIC_COMMAND_END(part);
