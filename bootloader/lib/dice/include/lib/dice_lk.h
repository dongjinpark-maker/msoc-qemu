/*
 * What lib/dice offers besides open-dice's own interface ("dice/android.h", "dice/dice.h").
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define DICE_LK_SHA512_SIZE 64

struct dice_buf {
    const void *data;
    size_t len;
};

/* SHA-512 over the buffers, one after the other. */
void dice_sha512_bufs(const struct dice_buf *bufs, size_t count,
                      uint8_t out[DICE_LK_SHA512_SIZE]);
