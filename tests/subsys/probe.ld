/* probe firmware: vector table at 0 of the sub-system's SRAM */
ENTRY(reset)
SECTIONS
{
	. = 0x0;
	.vectors : { KEEP(*(.vectors)) }
	. = 0x100;
	.text : { *(.text*) *(.rodata*) }
	/DISCARD/ : { *(.ARM.*) *(.comment) *(.note*) }
}
