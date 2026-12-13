/*
 * A/B slot selection on AOSP's default slot metadata. See include/target/ab_update.h.
 */
#include <target/ab_update.h>

#include <lib/cksum.h>
#include <lk/err.h>
#include <part.h>
#include <stdio.h>
#include <string.h>

/* struct bootloader_control (AOSP bootloader_message.h), as byte offsets. */
#define BC_OFFSET_IN_MISC   2048
#define BC_SIZE             32
#define BC_SUFFIX           0       /* char[4] */
#define BC_MAGIC            4       /* u32 LE */
#define BC_VERSION          8
#define BC_NB_SLOT          9       /* bits 0..2 */
#define BC_SLOT_INFO        12      /* 2 bytes per slot, 4 slots */
#define BC_CRC              28      /* u32 LE, crc32 of the bytes before it */

#define BC_MAGIC_VALUE      0x42414342u
#define BC_VERSION_VALUE    1
#define BC_MAX_PRIORITY     15
#define BC_MAX_TRIES        7
#define AB_SLOTS            2

struct slot {
    uint8_t priority;
    uint8_t tries;
    uint8_t successful;
};

static int current_slot = AB_SLOT_A;

static uint32_t rd32(const uint8_t *p) {
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr32(uint8_t *p, uint32_t v) {
    p[0] = v;
    p[1] = v >> 8;
    p[2] = v >> 16;
    p[3] = v >> 24;
}

static struct slot get_slot(const uint8_t *bc, int i) {
    const uint8_t b = bc[BC_SLOT_INFO + 2 * i];
    struct slot s = { .priority = b & 0xf, .tries = (b >> 4) & 0x7, .successful = b >> 7 };

    return s;
}

static void put_slot(uint8_t *bc, int i, struct slot s) {
    bc[BC_SLOT_INFO + 2 * i] = (s.priority & 0xf) | ((s.tries & 0x7) << 4) | (s.successful << 7);
}

static int bc_valid(const uint8_t *bc) {
    return rd32(bc + BC_MAGIC) == BC_MAGIC_VALUE &&
           rd32(bc + BC_CRC) == (uint32_t)crc32(0, bc, BC_CRC);
}

static void bc_default(uint8_t *bc) {
    const struct slot fresh = { BC_MAX_PRIORITY, BC_MAX_TRIES, 0 };

    memset(bc, 0, BC_SIZE);
    wr32(bc + BC_MAGIC, BC_MAGIC_VALUE);
    bc[BC_VERSION] = BC_VERSION_VALUE;
    bc[BC_NB_SLOT] = AB_SLOTS;
    for (int i = 0; i < AB_SLOTS; i++) {
        put_slot(bc, i, fresh);
    }
}

static int bc_load(void **misc, uint8_t *bc) {
    *misc = part_get("misc");
    if (!*misc) {
        printf("ab: no misc partition\n");
        return ERR_NOT_FOUND;
    }
    return part_read_partial(*misc, bc, BC_OFFSET_IN_MISC, BC_SIZE);
}

static int bc_store(void *misc, uint8_t *bc) {
    wr32(bc + BC_CRC, crc32(0, bc, BC_CRC));
    return part_write_partial(misc, bc, BC_OFFSET_IN_MISC, BC_SIZE);
}

/* Higher priority first, then a slot that already booted, then attempts left, then A. */
static int slot_better(struct slot a, struct slot b) {
    if (a.priority != b.priority) {
        return a.priority > b.priority;
    }
    if (a.successful != b.successful) {
        return a.successful > b.successful;
    }
    return a.tries > b.tries;
}

int ab_update_support(void) {
    return 1;
}

int ab_current_slot(void) {
    return current_slot;
}

int ab_update_slot_info_bootloader(void) {
    uint8_t bc[BC_SIZE];
    uint8_t before[BC_SIZE];
    void *misc;
    int best = -1;

    if (bc_load(&misc, bc)) {
        return AB_ERROR_NOT_SUPPORT;
    }
    memcpy(before, bc, sizeof(before));

    if (!bc_valid(bc)) {
        printf("ab: no valid slot metadata, starting from defaults\n");
        bc_default(bc);
    }

    for (int i = 0; i < AB_SLOTS; i++) {
        struct slot s = get_slot(bc, i);

        if (!s.successful && s.tries == 0) {
            s.priority = 0;         /* ran out of attempts */
            put_slot(bc, i, s);
        }
        if (s.priority > 0 && (best < 0 || slot_better(s, get_slot(bc, best)))) {
            best = i;
        }
    }

    if (best < 0) {
        printf("ab: no bootable slot\n");
        bc_store(misc, bc);
        return AB_ERROR_NO_SLOT;
    }

    struct slot s = get_slot(bc, best);
    if (!s.successful) {
        s.tries--;
        put_slot(bc, best, s);
    }

    memset(bc + BC_SUFFIX, 0, 4);
    bc[BC_SUFFIX] = '_';
    bc[BC_SUFFIX + 1] = 'a' + best;

    wr32(bc + BC_CRC, crc32(0, bc, BC_CRC));
    if (memcmp(before, bc, sizeof(before)) != 0 && bc_store(misc, bc)) {
        printf("ab: cannot write slot metadata\n");
    }

    current_slot = best;
    printf("ab: slot %c (priority %u, tries left %u, successful %u)\n", 'a' + best, s.priority,
           s.tries, s.successful);
    return best;
}

int ab_set_active(int slot) {
    uint8_t bc[BC_SIZE];
    void *misc;

    if (slot < 0 || slot >= AB_SLOTS) {
        return ERR_INVALID_ARGS;
    }
    if (bc_load(&misc, bc)) {
        return AB_ERROR_NOT_SUPPORT;
    }
    if (!bc_valid(bc)) {
        bc_default(bc);
    }

    for (int i = 0; i < AB_SLOTS; i++) {
        struct slot s = get_slot(bc, i);

        if (i == slot) {
            s.priority = BC_MAX_PRIORITY;
            s.tries = BC_MAX_TRIES;
            s.successful = 0;
        } else if (s.priority >= BC_MAX_PRIORITY) {
            s.priority = BC_MAX_PRIORITY - 1;
        }
        put_slot(bc, i, s);
    }
    return bc_store(misc, bc);
}

static struct slot slot_info(int slot) {
    const struct slot none = { 0, 0, 0 };
    uint8_t bc[BC_SIZE];
    void *misc;

    if (slot < 0 || slot >= AB_SLOTS || bc_load(&misc, bc) || !bc_valid(bc)) {
        return none;
    }
    return get_slot(bc, slot);
}

int ab_slot_successful(int slot) {
    return slot_info(slot).successful;
}

int ab_slot_unbootable(int slot) {
    const struct slot s = slot_info(slot);

    return s.priority == 0 || (!s.successful && s.tries == 0);
}

int ab_slot_retry_count(int slot) {
    return slot_info(slot).tries;
}
