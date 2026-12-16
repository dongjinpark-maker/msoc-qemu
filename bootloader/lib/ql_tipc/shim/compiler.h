/*
 * ql-tipc's trusty/sysdeps.h includes <compiler.h> for the platform's compiler macros; LK has
 * them in <lk/compiler.h>.
 */
#pragma once

#include <lk/compiler.h>

/* ql-tipc defines PAGE_SIZE itself (4 KiB), right after this; LK's is the same */
#ifdef PAGE_SIZE
_Static_assert(PAGE_SIZE == 4096, "ql-tipc assumes 4 KiB pages");
#undef PAGE_SIZE
#endif
