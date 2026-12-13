/* The ARM blob: one image from address 0, the entry first, bss last. */
ENTRY(pm_arm_entry)
SECTIONS
{
	. = 0;
	.text : { *(.text.entry) *(.text .text.* .glue_7 .glue_7t) }
	.rodata : { *(.rodata .rodata.*) }
	.data : { *(.data .data.*) }
	.bss : { *(.bss .bss.*) *(COMMON) }
	/DISCARD/ : { *(.comment) *(.note*) }
}
