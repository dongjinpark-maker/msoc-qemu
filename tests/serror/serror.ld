/* Code in the boot ROM (flash0, address 0), data in the secure RAM. */
ENTRY(_start)
SECTIONS
{
	. = 0x0;
	.text : { KEEP(*(.text.start)) *(.text*) *(.rodata*) }
	. = 0x02020000;
	.bss (NOLOAD) : { __bss_start = .; *(.bss*) *(COMMON) . = ALIGN(16); __bss_end = .; }
	/DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.data*) }
}
