/* The two functions of e2fsprogs' libuuid that libdm uses, for scripts/vts_build.sh */
#pragma once

#include <stdio.h>
#include <stdlib.h>

typedef unsigned char uuid_t[16];

static inline void uuid_generate(uuid_t u) {
    arc4random_buf(u, 16);
    u[6] = (u[6] & 0x0f) | 0x40; /* version 4, random */
    u[8] = (u[8] & 0x3f) | 0x80;
}

static inline void uuid_unparse_lower(const uuid_t u, char* out) {
    for (int i = 0; i < 16; i++) {
        out += sprintf(out, i == 4 || i == 6 || i == 8 || i == 10 ? "-%02x" : "%02x", u[i]);
    }
}
