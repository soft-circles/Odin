/* The smallest ROM layout a -no-crt build needs: no libdragon, no crt objects. libdragon's IPL3, which n64tool
   writes, loads the one 8-byte aligned segment and jumps to _start, which sets Status and $gp and zeroes .sbss and
   .bss before calling main. */
OUTPUT_FORMAT ("elf32-bigmips")
OUTPUT_ARCH (mips)
ENTRY (_start)

PHDRS {
	main PT_LOAD;
}

SECTIONS {
	.text 0x80000400 : {
		KEEP(*(.text.crtless_start))
		*(.text .text.*)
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
