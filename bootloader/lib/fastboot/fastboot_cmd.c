/*
 * Copyright@ Samsung Electronics Co. LTD
 *
 * This software is proprietary of Samsung Electronics.
 * No part of this software, either material or conceptual may be copied or distributed, transmitted,
 * transcribed, stored in a retrieval system or translated into any human or computer language in any form by any means,
 * electronic, mechanical, manual or otherwise, or disclosed
 * to third parties without the express written permission of Samsung Electronics.
 */

/*
 * Ported from the Exynos850 LK (lib/fastboot/fastboot_cmd.c) to upstream LK.
 *
 * Same structure: a table of command prefixes, one fb_do_*() per command, responses built
 * in a local buffer and handed to the transport.
 *
 * Changes from the Exynos source:
 *  - getvar reports the A/B slots (the Exynos build has A/B switched off) and the variables
 *    the fastboot host tool asks for (is-userspace, has-slot, slot-suffixes, ...);
 *  - "continue" is added: this machine has no key to leave fastboot with;
 *  - flash handles Android sparse images (fastboot_sparse.c) and refuses on a locked device;
 *  - erase clears the head and tail of the partition instead of all of it (no discard
 *    command in LK's virtio block driver, and zero-filling gigabytes takes minutes);
 *  - reboot requests go to the misc partition through set_reboot_mode() instead of the PMU;
 *  - ramdump, diskdump, diskinfo, partinfo and the debug-snapshot items are left out
 *    (they serve Exynos debug features that do not exist here);
 *  - lock/unlock answers that the lock state cannot be changed (no RPMB).
 */

#include <lib/fastboot.h>

#include <lk/debug.h>
#include <lk/err.h>
#include <part.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <target/ab_update.h>
#include <target/board.h>
#include <target/boot_layout.h>
#include <target/bootinfo.h>

#define FB_RESPONSE_BUFFER_SIZE 128

unsigned int download_size;
unsigned int downloaded_data_size;

static int continue_requested;

struct cmd_fastboot {
    const char *cmd_name;
    int (*handler)(const char *, unsigned int);
};

struct cmd_fastboot_variable {
    const char *name;
    void (*get)(const char *arg, char *value, size_t len);
};

static int slot_from_arg(const char *arg) {
    if (arg[0] == '_') {
        arg++;
    }
    if (!strcmp(arg, "a")) {
        return AB_SLOT_A;
    }
    if (!strcmp(arg, "b")) {
        return AB_SLOT_B;
    }
    return -1;
}

static void var_version(const char *arg, char *v, size_t len) {
    strlcpy(v, FASTBOOT_VERSION, len);
}

static void var_version_bootloader(const char *arg, char *v, size_t len) {
    strlcpy(v, board_bootloader_version(), len);
}

static void var_product(const char *arg, char *v, size_t len) {
    strlcpy(v, board_product_name(), len);
}

static void var_serialno(const char *arg, char *v, size_t len) {
    board_serialno(v, len);
}

static void var_max_download_size(const char *arg, char *v, size_t len) {
    snprintf(v, len, "0x%lx", FASTBOOT_TRANSFER_BUFFER_SIZE);
}

static void var_slot_count(const char *arg, char *v, size_t len) {
    strlcpy(v, "2", len);
}

static void var_slot_suffixes(const char *arg, char *v, size_t len) {
    strlcpy(v, "_a,_b", len);
}

static void var_current_slot(const char *arg, char *v, size_t len) {
    strlcpy(v, ab_current_slot() == AB_SLOT_B ? "b" : "a", len);
}

static void var_unlocked(const char *arg, char *v, size_t len) {
    strlcpy(v, get_lock_state() ? "no" : "yes", len);
}

static void var_is_userspace(const char *arg, char *v, size_t len) {
    strlcpy(v, "no", len);
}

static void var_secure(const char *arg, char *v, size_t len) {
    strlcpy(v, get_lock_state() ? "yes" : "no", len);
}

/* variables without an argument, also what "getvar all" lists */
static const struct cmd_fastboot_variable var_list[] = {
    { "version", var_version },
    { "version-bootloader", var_version_bootloader },
    { "product", var_product },
    { "serialno", var_serialno },
    { "max-download-size", var_max_download_size },
    { "slot-count", var_slot_count },
    { "slot-suffixes", var_slot_suffixes },
    { "current-slot", var_current_slot },
    { "unlocked", var_unlocked },
    { "secure", var_secure },
    { "is-userspace", var_is_userspace },
};

int fb_do_getvar(const char *cmd_buffer, unsigned int rx_sz) {
    char response[FB_RESPONSE_BUFFER_SIZE];
    char *value = response + 4;
    const size_t value_len = sizeof(response) - 4;
    const char *var = cmd_buffer + 7;
    const char *arg = strchr(var, ':');

    snprintf(response, sizeof(response), "OKAY");
    arg = arg ? arg + 1 : "";

    if (!strcmp(var, "all")) {
        for (size_t i = 0; i < countof(var_list); i++) {
            char info[FB_RESPONSE_BUFFER_SIZE];
            char v[64];

            var_list[i].get("", v, sizeof(v));
            snprintf(info, sizeof(info), "INFO%s:%s", var_list[i].name, v);
            fastboot_send_info(info, strlen(info));
        }
        snprintf(response, sizeof(response), "OKAYDone!");
    } else if (!memcmp(var, "partition-type:", strlen("partition-type:"))) {
        if (!part_get(arg)) {
            snprintf(response, sizeof(response), "FAILpartition does not exist");
        } else {
            /* the bootloader does not look inside partitions */
            strlcpy(value, "raw", value_len);
        }
    } else if (!memcmp(var, "partition-size:", strlen("partition-size:"))) {
        void *part = part_get(arg);

        if (!part) {
            snprintf(response, sizeof(response), "FAILpartition does not exist");
        } else {
            snprintf(value, value_len, "0x%llx", (unsigned long long)part_get_size_in_bytes(part));
        }
    } else if (!memcmp(var, "is-logical:", strlen("is-logical:"))) {
        /* partitions inside "super" are only known to userspace fastboot */
        strlcpy(value, "no", value_len);
    } else if (!memcmp(var, "has-slot:", strlen("has-slot:"))) {
        char name[64];

        snprintf(name, sizeof(name), "%s_a", arg);
        strlcpy(value, part_get(name) ? "yes" : "no", value_len);
    } else if (!memcmp(var, "slot-successful:", strlen("slot-successful:")) ||
               !memcmp(var, "slot-unbootable:", strlen("slot-unbootable:")) ||
               !memcmp(var, "slot-retry-count:", strlen("slot-retry-count:"))) {
        const int slot = slot_from_arg(arg);

        if (slot < 0) {
            snprintf(response, sizeof(response), "FAILinvalid slot");
        } else if (var[5] == 's') {
            strlcpy(value, ab_slot_successful(slot) ? "yes" : "no", value_len);
        } else if (var[5] == 'u') {
            strlcpy(value, ab_slot_unbootable(slot) ? "yes" : "no", value_len);
        } else {
            snprintf(value, value_len, "%d", ab_slot_retry_count(slot));
        }
    } else {
        size_t i;

        for (i = 0; i < countof(var_list); i++) {
            if (!strcmp(var, var_list[i].name)) {
                var_list[i].get(arg, value, value_len);
                break;
            }
        }
        if (i == countof(var_list)) {
            snprintf(response, sizeof(response), "FAILunknown variable");
        }
    }

    fastboot_send_status(response, strlen(response), FASTBOOT_TX_ASYNC);

    return 0;
}

#define ERASE_HEAD_SIZE (32 * 1024 * 1024)
#define ERASE_TAIL_SIZE (1024 * 1024)

int fb_do_erase(const char *cmd_buffer, unsigned int rx_sz) {
    char response[FB_RESPONSE_BUFFER_SIZE];
    const char *key = cmd_buffer + 6;
    void *part = part_get(key);
    int status = 0;

    if (!part) {
        snprintf(response, sizeof(response), "FAILpartition does not exist");
        fastboot_send_status(response, strlen(response), FASTBOOT_TX_ASYNC);
        return 0;
    }
    if (get_lock_state()) {
        snprintf(response, sizeof(response), "FAILDevice is locked");
        fastboot_send_status(response, strlen(response), FASTBOOT_TX_ASYNC);
        return 1;
    }

    printf("erasing(formatting) '%s'\n", key);

    const uint64_t size = part_get_size_in_bytes(part);
    const uint64_t head = MIN(size, (uint64_t)ERASE_HEAD_SIZE);
    const uint64_t tail = (size > head) ? MIN(size - head, (uint64_t)ERASE_TAIL_SIZE) : 0;
    const size_t chunk = 1024 * 1024;
    uint8_t *zero = calloc(1, chunk);

    if (!zero) {
        status = ERR_NO_MEMORY;
    }
    for (uint64_t off = 0; !status && off < head; off += chunk) {
        status = part_write_partial(part, zero, off, MIN((uint64_t)chunk, head - off));
    }
    if (!status && tail) {
        status = part_write_partial(part, zero, size - tail, tail);
    }
    free(zero);

    if (status) {
        snprintf(response, sizeof(response), "FAILfailed to erase partition");
    } else {
        printf("partition '%s' erased (first %llu MiB and last %llu KiB cleared)\n", key,
               (unsigned long long)(head >> 20), (unsigned long long)(tail >> 10));
        snprintf(response, sizeof(response), "OKAY");
    }

    fastboot_send_status(response, strlen(response), FASTBOOT_TX_ASYNC);

    return 0;
}

static void flash_using_part(const char *key, char *response, size_t response_len, uint32_t size,
                             void *addr) {
    void *part = part_get(key);

    if (!part) {
        snprintf(response, response_len, "FAILpartition does not exist");
        return;
    }

    const char *err = fastboot_write_image(part, addr, size);
    if (err) {
        printf("flashing '%s' failed: %s\n", key, err);
        snprintf(response, response_len, "FAIL%s", err);
    } else {
        printf("partition '%s' flashed\n\n", key);
        snprintf(response, response_len, "OKAY");
    }
}

int fb_do_flash(const char *cmd_buffer, unsigned int rx_sz) {
    char response[FB_RESPONSE_BUFFER_SIZE];

    if (get_lock_state() == 1) {
        snprintf(response, sizeof(response), "FAILDevice is locked");
        fastboot_send_status(response, strlen(response), FASTBOOT_TX_ASYNC);
        return 1;
    }
    if (downloaded_data_size == 0) {
        snprintf(response, sizeof(response), "FAILno image downloaded");
        fastboot_send_status(response, strlen(response), FASTBOOT_TX_ASYNC);
        return 1;
    }

    dprintf(ALWAYS, "flash\n");

    flash_using_part(cmd_buffer + 6, response, sizeof(response), downloaded_data_size,
                     boot_phys_to_virt(FASTBOOT_TRANSFER_BUFFER));

    fastboot_send_status(response, strlen(response), FASTBOOT_TX_ASYNC);

    return 0;
}

int fb_do_reboot(const char *cmd_buffer, unsigned int rx_sz) {
    char response[FB_RESPONSE_BUFFER_SIZE];

    snprintf(response, sizeof(response), "OKAY");
    fastboot_send_status(response, strlen(response), FASTBOOT_TX_SYNC);

    if (!memcmp(cmd_buffer, "reboot-bootloader", strlen("reboot-bootloader"))) {
        set_reboot_mode(REBOOT_MODE_FASTBOOT);
    } else if (!memcmp(cmd_buffer, "reboot-fastboot", strlen("reboot-fastboot"))) {
        set_reboot_mode(REBOOT_MODE_FASTBOOT_USER);
    } else if (!memcmp(cmd_buffer, "reboot-recovery", strlen("reboot-recovery"))) {
        set_reboot_mode(REBOOT_MODE_RECOVERY);
    } else {
        set_reboot_mode(0);
    }

    board_reset();

    return 0;
}

int fb_do_download(const char *cmd_buffer, unsigned int rx_sz) {
    char response[FB_RESPONSE_BUFFER_SIZE];

    /* Get download size */
    download_size = (unsigned int)strtoul(cmd_buffer + 9, NULL, 16);
    downloaded_data_size = 0;

    if (download_size == 0 || download_size > FASTBOOT_TRANSFER_BUFFER_SIZE) {
        snprintf(response, sizeof(response), "FAILdata too large");
        download_size = 0;
        fastboot_send_status(response, strlen(response), FASTBOOT_TX_ASYNC);
        return 1;
    }

    /* Set payload phase to rx data */
    fastboot_set_payload_data(USBDIR_OUT, boot_phys_to_virt(FASTBOOT_TRANSFER_BUFFER),
                              download_size);

    snprintf(response, sizeof(response), "DATA%08x", download_size);
    fastboot_send_status(response, strlen(response), FASTBOOT_TX_ASYNC);

    return 0;
}

int fb_do_set_active(const char *cmd_buffer, unsigned int rx_sz) {
    char response[FB_RESPONSE_BUFFER_SIZE];
    const int slot = slot_from_arg(cmd_buffer + 11);

    snprintf(response, sizeof(response), "OKAY");
    if (slot < 0) {
        snprintf(response, sizeof(response), "FAILinvalid slot");
    } else {
        printf("Set slot '%c' active.\n", 'a' + slot);
        if (ab_set_active(slot)) {
            snprintf(response, sizeof(response), "FAILcannot write slot metadata");
        }
    }

    fastboot_send_status(response, strlen(response), FASTBOOT_TX_ASYNC);

    return 0;
}

/* Lock/unlock device */
int fb_do_flashing(const char *cmd_buffer, unsigned int rx_sz) {
    char response[FB_RESPONSE_BUFFER_SIZE];
    const char *sub = cmd_buffer + 9;

    snprintf(response, sizeof(response), "OKAY");
    if (!strcmp(sub, "lock") || !strcmp(sub, "unlock")) {
        const int lock = !strcmp(sub, "lock");

        printf("%s this device.\n", lock ? "Lock" : "Unlock");
        if (set_lock_state(lock)) {
            snprintf(response, sizeof(response), "FAILlock state cannot be changed on this device");
        }
    } else if (!strcmp(sub, "get_unlock_ability")) {
        snprintf(response + 4, sizeof(response) - 4, "%d", 1);
    } else {
        snprintf(response, sizeof(response), "FAILunsupported command");
    }

    fastboot_send_status(response, strlen(response), FASTBOOT_TX_ASYNC);

    return 0;
}

int fb_do_oem(const char *cmd_buffer, unsigned int rx_sz) {
    char response[FB_RESPONSE_BUFFER_SIZE];

    printf("Unsupported oem command!\n");
    snprintf(response, sizeof(response), "FAILunsupported command");
    fastboot_send_status(response, strlen(response), FASTBOOT_TX_ASYNC);

    return 0;
}

int fb_do_continue(const char *cmd_buffer, unsigned int rx_sz) {
    char response[FB_RESPONSE_BUFFER_SIZE];

    snprintf(response, sizeof(response), "OKAY");
    fastboot_send_status(response, strlen(response), FASTBOOT_TX_SYNC);
    continue_requested = 1;

    return 0;
}

static const struct cmd_fastboot cmd_list[] = {
    { "reboot", fb_do_reboot },
    { "flash:", fb_do_flash },
    { "erase:", fb_do_erase },
    { "download:", fb_do_download },
    { "getvar:", fb_do_getvar },
    { "set_active:", fb_do_set_active },
    { "flashing ", fb_do_flashing },
    { "oem", fb_do_oem },
    { "continue", fb_do_continue },
};

int rx_handler(const unsigned char *buffer, unsigned int buffer_size) {
    unsigned int i;
    const char *cmd_buffer;

    cmd_buffer = (const char *)buffer;

    printf("fb: %s\n", cmd_buffer);

    for (i = 0; i < countof(cmd_list); i++) {
        if (!memcmp(cmd_buffer, cmd_list[i].cmd_name, strlen(cmd_list[i].cmd_name))) {
            cmd_list[i].handler(cmd_buffer, buffer_size);
            return 0;
        }
    }

    fastboot_send_status("FAILunknown command", strlen("FAILunknown command"), FASTBOOT_TX_ASYNC);
    return 0;
}

void fb_cmd_set_downloaded_sz(unsigned int sz) {
    downloaded_data_size += sz;
}

int fb_cmd_continue_requested(void) {
    return continue_requested;
}
