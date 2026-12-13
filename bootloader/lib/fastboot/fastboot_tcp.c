/*
 * fastboot over TCP: the transport under fastboot_cmd.c.
 *
 * Protocol (AOSP system/core/fastboot/README.md, "TCP Protocol v1"): after connecting, both
 * sides send "FB01". Every message after that, in either direction, is an 8 byte big-endian
 * length followed by that many bytes: a command, a response, or download data.
 *
 * Uses LK's minip stack, which is IPv4 only. The board brings the interface up and says
 * which address it has (target/board.h).
 */
#include <lib/fastboot.h>

#include <lib/minip.h>
#include <lk/err.h>
#include <platform.h>
#include <stdio.h>
#include <string.h>
#include <target/board.h>
#include <target/boot_layout.h>

#define FB_COMMAND_MAX  4096

static tcp_socket_t *conn;

/* download in progress: where the payload goes and how much of it is still to come */
static uint8_t *payload_buf;
static unsigned int payload_left;

static int read_full(void *buf, size_t len) {
    uint8_t *p = buf;

    while (len) {
        ssize_t got = tcp_read(conn, p, len);

        if (got <= 0) {
            return -1;
        }
        p += got;
        len -= got;
    }
    return 0;
}

static int write_full(const void *buf, size_t len) {
    const uint8_t *p = buf;

    while (len) {
        ssize_t put = tcp_write(conn, p, len);

        if (put <= 0) {
            return -1;
        }
        p += put;
        len -= put;
    }
    return 0;
}

static int write_message(const char *data, unsigned int len) {
    uint8_t hdr[8] = { 0, 0, 0, 0, len >> 24, len >> 16, len >> 8, len };

    if (!conn || write_full(hdr, sizeof(hdr)) || write_full(data, len)) {
        return -1;
    }
    return 0;
}

int fastboot_send_status(const char *response, unsigned int len, int sync) {
    return write_message(response, len);
}

int fastboot_send_info(const char *response, unsigned int len) {
    return write_message(response, len);
}

void fastboot_set_payload_data(int dir, void *buf, unsigned int len) {
    payload_buf = buf;
    payload_left = len;
}

/* One connection: handshake, then messages until the host goes away or says "continue". */
static void serve_connection(void) {
    static char command[FB_COMMAND_MAX];
    char hello[4];

    if (read_full(hello, sizeof(hello)) || memcmp(hello, "FB", 2) != 0 ||
        write_full("FB01", 4)) {
        printf("fastboot: bad handshake\n");
        return;
    }

    payload_left = 0;

    for (;;) {
        uint8_t hdr[8];
        uint64_t len = 0;

        if (read_full(hdr, sizeof(hdr))) {
            return;
        }
        for (int i = 0; i < 8; i++) {
            len = (len << 8) | hdr[i];
        }

        if (payload_left) {
            /* download data, possibly split over several messages */
            if (len > payload_left) {
                printf("fastboot: more data than announced\n");
                return;
            }
            if (read_full(payload_buf, len)) {
                return;
            }
            payload_buf += len;
            payload_left -= len;
            fb_cmd_set_downloaded_sz(len);
            if (payload_left == 0) {
                printf("fastboot: downloaded %u bytes\n", downloaded_data_size);
                fastboot_send_status("OKAY", 4, FASTBOOT_TX_ASYNC);
            }
            continue;
        }

        if (len == 0 || len >= sizeof(command)) {
            printf("fastboot: command of %llu bytes\n", (unsigned long long)len);
            return;
        }
        if (read_full(command, len)) {
            return;
        }
        command[len] = '\0';

        rx_handler((const unsigned char *)command, len);

        if (fb_cmd_continue_requested()) {
            return;
        }
    }
}

int fastboot_start(void) {
    tcp_socket_t *listener;
    char addr[32];
    status_t err;

    if (boot_mem_reserve(FASTBOOT_TRANSFER_BUFFER, FASTBOOT_TRANSFER_BUFFER_SIZE)) {
        printf("fastboot: no memory for the download buffer\n");
        return ERR_NO_MEMORY;
    }

    err = board_fastboot_net_up(addr, sizeof(addr));
    if (err) {
        printf("fastboot: no network interface (%d)\n", err);
        return err;
    }

    err = tcp_open_listen(&listener, FASTBOOT_TCP_PORT);
    if (err) {
        printf("fastboot: cannot listen on port %d (%d)\n", FASTBOOT_TCP_PORT, err);
        return err;
    }

    printf("\nfastboot: waiting on tcp:%s:%d\n", addr, FASTBOOT_TCP_PORT);

    while (!fb_cmd_continue_requested()) {
        if (tcp_accept_timeout(listener, &conn, INFINITE_TIME) != NO_ERROR) {
            continue;
        }
        serve_connection();
        tcp_close(conn);
        conn = NULL;
    }

    tcp_close(listener);
    printf("fastboot: continue\n");
    return 0;
}
