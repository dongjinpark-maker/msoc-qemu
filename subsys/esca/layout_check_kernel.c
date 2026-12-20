/*
 * Build-time check only (scripts/esca_fw_build.sh): the structures of the firmware headers
 * as the AP's 64-bit kernel sees them must put the fields at the same places as the firmware
 * does (layout_check.h).
 */
typedef unsigned long long u64;
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;
typedef signed int s32;
typedef _Bool bool;
struct work_struct;

#define IS_ENABLED(x)		1

#include <soc/samsung/esca/fw_header/framework_v3.h>
#include <soc/samsung/esca/fw_header/ipc_defs.h>
#include "layout_check.h"
