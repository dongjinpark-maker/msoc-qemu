/*
 * Reboot mode from the bootloader control block in misc. See include/target/bootinfo.h.
 */
#include <target/bootinfo.h>

#include <part.h>
#include <stdio.h>
#include <string.h>

/* struct bootloader_message (AOSP): command[32], status[32], recovery[768] from offset 0 of misc. */
#define BCB_COMMAND_SIZE    32
#define BCB_RECOVERY_OFFSET 64
#define BCB_RECOVERY_SIZE   768

static int mode_valid;
static unsigned int mode;

static void *bcb_read_command(char *command) {
    void *misc = part_get("misc");

    memset(command, 0, BCB_COMMAND_SIZE);
    if (!misc || part_read_partial(misc, command, 0, BCB_COMMAND_SIZE)) {
        printf("bootinfo: cannot read misc\n");
        return NULL;
    }
    command[BCB_COMMAND_SIZE - 1] = '\0';
    return misc;
}

unsigned int get_reboot_mode(void) {
    char command[BCB_COMMAND_SIZE];

    if (mode_valid) {
        return mode;
    }

    mode = REBOOT_MODE_NORMAL;
    if (bcb_read_command(command)) {
        if (strcmp(command, "boot-recovery") == 0) {
            mode = REBOOT_MODE_RECOVERY;
        } else if (strcmp(command, "boot-fastboot") == 0) {
            mode = REBOOT_MODE_FASTBOOT_USER;
        } else if (strcmp(command, "bootonce-bootloader") == 0) {
            mode = REBOOT_MODE_FASTBOOT;
        }
        if (command[0]) {
            printf("bootinfo: misc command '%s' -> reboot mode %u\n", command, mode);
        }
    }
    mode_valid = 1;
    return mode;
}

void set_reboot_mode(unsigned int new_mode) {
    char command[BCB_COMMAND_SIZE];
    void *misc = bcb_read_command(command);

    if (!misc) {
        return;
    }

    if (new_mode == REBOOT_MODE_FASTBOOT) {
        memset(command, 0, sizeof(command));
        strlcpy(command, "bootonce-bootloader", sizeof(command));
    } else if (new_mode == REBOOT_MODE_RECOVERY || new_mode == REBOOT_MODE_FASTBOOT_USER) {
        /* what Android writes for "reboot recovery" / "reboot fastboot" */
        static char recovery[BCB_RECOVERY_SIZE];

        memset(recovery, 0, sizeof(recovery));
        strlcpy(recovery, new_mode == REBOOT_MODE_RECOVERY ? "recovery\n" : "recovery\n--fastboot\n",
                sizeof(recovery));
        if (part_write_partial(misc, recovery, BCB_RECOVERY_OFFSET, sizeof(recovery))) {
            printf("bootinfo: cannot write misc\n");
        }
        memset(command, 0, sizeof(command));
        strlcpy(command, new_mode == REBOOT_MODE_RECOVERY ? "boot-recovery" : "boot-fastboot",
                sizeof(command));
    } else if (new_mode == REBOOT_MODE_NORMAL) {
        /* recovery and fastbootd clear their own request; only "bootonce" is ours to clear */
        if (strcmp(command, "bootonce-bootloader") != 0) {
            mode = new_mode;
            mode_valid = 1;
            return;
        }
        memset(command, 0, sizeof(command));
    } else {
        return;
    }

    if (part_write_partial(misc, command, 0, sizeof(command))) {
        printf("bootinfo: cannot write misc\n");
    }
    mode = new_mode;
    mode_valid = 1;
}

int is_recovery_reboot_mode(void) {
    return get_reboot_mode() == REBOOT_MODE_RECOVERY;
}

int is_fastbootd_reboot_mode(void) {
    return get_reboot_mode() == REBOOT_MODE_FASTBOOT_USER;
}

int is_first_boot(void) {
    return 1;
}
