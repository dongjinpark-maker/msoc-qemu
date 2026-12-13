/*
 * fastboot in the bootloader.
 *
 * The command layer (fastboot_cmd.c) is ported from the Exynos850 LK and keeps its names.
 * The transport is different: the Exynos one is a USB gadget, this machine has no USB device
 * controller, so the commands travel over TCP (fastboot's own TCP framing, port 5554).
 */
#pragma once

#include <lk/compiler.h>
#include <stdint.h>

#define FASTBOOT_VERSION            "0.4"
#define FASTBOOT_TCP_PORT           5554

#define FASTBOOT_TX_ASYNC           0
#define FASTBOOT_TX_SYNC            1

#define USBDIR_OUT                  0   /* host to device: the only direction used here */

__BEGIN_CDECLS

/*
 * Serve fastboot until the host sends "continue" (returns 0) or a reboot command (does not
 * return). Returns a negative value when the transport cannot be brought up.
 */
int fastboot_start(void);

/* transport, called by the command layer */
int fastboot_send_status(const char *response, unsigned int len, int sync);
int fastboot_send_info(const char *response, unsigned int len);
void fastboot_set_payload_data(int dir, void *buf, unsigned int len);

/* command layer, called by the transport */
int rx_handler(const unsigned char *buffer, unsigned int buffer_size);
void fb_cmd_set_downloaded_sz(unsigned int sz);
int fb_cmd_continue_requested(void);

extern unsigned int download_size;
extern unsigned int downloaded_data_size;

/* fastboot_sparse.c: write a downloaded image, raw or Android sparse. NULL on success. */
const char *fastboot_write_image(void *part, const void *image, uint64_t size);

__END_CDECLS
