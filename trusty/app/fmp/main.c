/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * FMP trusted app: makes the wrapping key of FMP at every boot, gives it to the hardware, and
 * does for the kernel what needs a storage key in the clear (fmp_kw.c).
 *
 * This part is Trusty's: registers, the service port, the storage key from the hardware key
 * service. The app is to move to a root of trust of its own; fmp_kw.c and the messages are
 * made to move with it.
 *
 * It uses neither secure storage nor anything else that needs the normal world: the kernel
 * waits for it while encrypted I/O stands still.
 */
#define TLOG_TAG "fmp"
#define TLOG_LVL TLOG_LVL_INFO /* one line per boot: does FMP have its key? */

#include <lib/hwkey/hwkey.h>
#include <lib/tipc/tipc.h>
#include <lib/tipc/tipc_srv.h>
#include <lk/err_ptr.h>
#include <string.h>
#include <sys/mman.h>
#include <trusty_ipc.h>
#include <trusty_log.h>
#include <uapi/err.h>
#include <uapi/mm.h>

#include "fmp_crypto.h"
#include "fmp_kw.h"

/* the page of the wrapping key, manifest.json; machine/include/hw/arm/msoc_ufs.h */
#define KW_MMIO_ID 1
#define KW_PAGE_BYTES 0x1000
#define KW_PBK0 0x00
#define KW_IV0 0x20
#define KW_VALID 0x30

static struct fmp_kw kw;

static void write_words(volatile uint32_t* regs, size_t offset, const uint8_t* p, size_t len) {
    for (size_t i = 0; i < len; i += 4) {
        uint32_t v;

        memcpy(&v, p + i, 4);
        regs[(offset + i) / 4] = v;
    }
}

/* true if FMP has the wrapping key of this app */
static bool set_wrapping_key(void) {
    volatile uint32_t* regs = mmap(NULL, KW_PAGE_BYTES, PROT_READ | PROT_WRITE,
                                   MMAP_FLAG_IO_HANDLE, KW_MMIO_ID, 0);

    if (regs == MAP_FAILED) {
        TLOGE("cannot map the registers of the wrapping key\n");
        return false;
    }
    if (regs[KW_VALID / 4] & 1) {
        /*
         * The app has run before in this boot. The kernel holds keys that are wrapped with the
         * key in FMP, and puts them into the slots again after a reset of the controller: with
         * a new one /data would be lost to it. The old one is gone here, so nothing more can be
         * prepared until the next boot.
         */
        TLOGE("FMP has a wrapping key already: no new keys until the next boot\n");
        return false;
    }
    if (!fmp_random(kw.pbk, sizeof(kw.pbk)) || !fmp_random(kw.iv, sizeof(kw.iv)) ||
        !fmp_random(kw.secret_key, sizeof(kw.secret_key))) {
        TLOGE("no random numbers\n");
        return false;
    }
    write_words(regs, KW_PBK0, kw.pbk, sizeof(kw.pbk));
    write_words(regs, KW_IV0, kw.iv, sizeof(kw.iv));
    regs[KW_VALID / 4] = 1;
    if (!(regs[KW_VALID / 4] & 1)) {
        TLOGI("no FMP on this machine\n");
        return false;
    }
    if (munmap((void*)regs, KW_PAGE_BYTES)) {
        TLOGW("the registers stay mapped\n");
    }
    TLOGI("FMP has the wrapping key of this boot\n");
    return true;
}

bool fmp_kw_get_storage_key(uint8_t key[FMP_KW_KEY_BYTES]) {
    /* do not change: the keys that vold has stored depend on it */
    static const uint8_t context[FMP_KW_KEY_BYTES] = "msoc FMP storage key 1";
    uint32_t version = HWKEY_KDF_VERSION_1;
    long rc = hwkey_open();
    hwkey_session_t session = (hwkey_session_t)rc;

    if (rc >= 0) {
        rc = hwkey_derive(session, &version, context, key, FMP_KW_KEY_BYTES);
        hwkey_close(session);
    }
    if (rc < 0) {
        TLOGE("no storage key: %ld\n", rc);
    }
    return rc >= 0;
}

static int on_message(const struct tipc_port* port, handle_t chan, void* ctx) {
    static const char* const names[] = {"?", "generate", "import", "prepare", "derive secret"};
    struct fmp_kw_msg msg;
    uint32_t cmd;
    int rc = tipc_recv1(chan, sizeof(msg), &msg, sizeof(msg));

    if (rc == (int)sizeof(msg)) {
        cmd = msg.cmd;
        fmp_kw_handle(&kw, &msg);
        if (msg.status != FMP_KW_OK) {
            TLOGW("%s: status %u\n", cmd < countof(names) ? names[cmd] : "?", msg.status);
        }
        rc = tipc_send1(chan, &msg, sizeof(msg));
        rc = rc == (int)sizeof(msg) ? NO_ERROR : rc < 0 ? rc : ERR_BAD_LEN;
    } else if (rc >= 0) {
        rc = ERR_BAD_LEN;
    }
    fmp_wipe(&msg, sizeof(msg));
    return rc; /* an error closes the channel */
}

int main(void) {
    static const struct tipc_port_acl acl = {.flags = IPC_PORT_ALLOW_NS_CONNECT};
    static const struct tipc_port port = {
            .name = FMP_KW_PORT,
            .msg_max_size = sizeof(struct fmp_kw_msg),
            .msg_queue_len = 1,
            .acl = &acl,
    };
    static const struct tipc_srv_ops ops = {.on_message = on_message};
    struct tipc_hset* hset;
    int rc;

    kw.ready = set_wrapping_key();

    hset = tipc_hset_create();
    if (IS_ERR(hset)) {
        return PTR_ERR(hset);
    }
    rc = tipc_add_service(hset, &port, 1, 0, &ops);
    if (rc < 0) {
        return rc;
    }
    return tipc_run_event_loop(hset);
}
