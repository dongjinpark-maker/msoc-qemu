/*
 * msoc test partition: one flat image, linked where it runs. The partition package is
 * loaded at the manifest's load-address (0x04000000) and holds the image 0x4000 into it
 * (entrypoint-offset). .bss is not in the file; the entry code clears it.
 */
ENTRY(_start)
SECTIONS
{
	. = 0x04004000;
	.text   : { *(.text.boot) *(.text*) }
	.rodata : { *(.rodata*) }
	.data   : { *(.data*) }
	. = ALIGN(4096);
	__bss_start = .;
	.bss (NOLOAD) : { *(.bss*) *(COMMON) }
	. = ALIGN(4096);
	__bss_end = .;
	/DISCARD/ : { *(.note*) *(.comment) *(.eh_frame*) }
}
