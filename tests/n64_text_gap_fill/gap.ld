/* n64_embedder.ld with a gap after _start: the link fills it from the code the script places after it. */
OUTPUT_FORMAT ("elf32-bigmips")
OUTPUT_ARCH (mips)
ENTRY (_start)

PHDRS {
	main PT_LOAD;
}

SECTIONS {
	.text 0x80000400 : {
		KEEP(*(.text.crtless_start))
		__odin_n64_fill = .;
		. = 0x80001000;
		__odin_n64_fill_end = .;
		__odin_n64_fill_from = .;
		*(.text .text.*)
		__odin_n64_fill_to = .;
		. = ALIGN(8);
	} :main
	.rodata : ALIGN(8) { *(.rodata .rodata.*) *(.odinti) *(.eh_frame) . = ALIGN(8); } :main
	.data : ALIGN(8) { *(.data .data.*) . = ALIGN(8); } :main
	.sdata : ALIGN(8) {
		_gp = . + 0x8000;
		*(.sdata .sdata.* .lit4 .lit8)
		. = ALIGN(8);
	} :main
	.sbss (NOLOAD) : ALIGN(8) {
		__bss_start = .;
		*(.sbss .sbss.* .scommon)
	} :main
	.bss (NOLOAD) : ALIGN(8) {
		*(.bss .bss.* COMMON)
		. = ALIGN(8);
		__bss_end = .;
	} :main
	/DISCARD/ : { *(.MIPS.abiflags) *(.reginfo) *(.comment) }
}
