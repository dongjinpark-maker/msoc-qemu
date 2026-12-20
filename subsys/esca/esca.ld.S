/*
 * ESCA firmware image: private part first, then the part the AP takes pointers into
 * (from SEC_SIZE), with struct esca_framework at the address the device tree gives.
 */
#include "plat.h"

ENTRY(reset_handler)
MEMORY
{
	SEC (rwx) : ORIGIN = 0, LENGTH = SEC_SIZE
	SHR (rw)  : ORIGIN = SEC_SIZE, LENGTH = SRAM_SIZE - SEC_SIZE
}
SECTIONS
{
	.vectors 0 : { KEEP(*(.vectors)) } > SEC
	.text : { *(.text*) *(.rodata*) } > SEC
	.data : { . = ALIGN(4); *(.data*) } > SEC
	.bss (NOLOAD) : {
		. = ALIGN(4);
		__bss_start = .;
		*(.bss*) *(COMMON)
		. = ALIGN(4);
		__bss_end = .;
	} > SEC
	.stack (NOLOAD) : {
		. = ALIGN(8);
		. += STACK_SIZE;
		__stack_top = .;
	} > SEC

	.shared SEC_SIZE : { *(.shared*) } > SHR
	ASSERT(. <= INITDATA_BASE, "shared data runs into struct esca_framework")
	.initdata INITDATA_BASE : { KEEP(*(.initdata)) } > SHR
	__image_end = .;
#ifdef FVMAP_OFFSET
	ASSERT(. <= FVMAP_OFFSET, "image runs into the fvmap area")
#endif

	/DISCARD/ : { *(.ARM.*) *(.comment) *(.note*) }
}
