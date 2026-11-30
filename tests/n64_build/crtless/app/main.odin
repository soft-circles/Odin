#+build n64
package crtless

import "base:intrinsics"
import "base:runtime"

// The hooks a -no-crt ROM's embedder defines. This probe writes through the ISViewer that ares emulates, takes its
// heap from a static block and stops in a loop.

@(private)
ISVIEWER_LENGTH :: 0xB3FF_0014
@(private)
ISVIEWER_BUFFER :: 0xB3FF_0020

@(export, link_name="__odin_n64_write")
odin_n64_write :: proc "c" (data: rawptr, size: int) -> int {
	bytes := ([^]u8)(data)
	n := min(size, 512)
	for i := 0; i < n; i += 4 {
		word: u32
		for j in 0..<4 {
			b := u32(i+j < n ? bytes[i+j] : 0)
			word |= b << u32(24 - 8*j)
		}
		intrinsics.volatile_store((^u32)(uintptr(ISVIEWER_BUFFER) + uintptr(i)), word)
	}
	intrinsics.volatile_store((^u32)(uintptr(ISVIEWER_LENGTH)), u32(n))
	return n
}

@(export, link_name="__odin_n64_abort")
odin_n64_abort :: proc "c" () -> ! {
	for {}
}

@(private)
heap: [64 * 1024]u8
@(private)
heap_used: int

// Each block keeps its size in the 8 bytes before it, so a resize knows how much to copy.
@(export, link_name="__odin_n64_heap_alloc")
odin_n64_heap_alloc :: proc "c" (size: int) -> rawptr {
	need := (size + 15) &~ 7
	if heap_used + need > len(heap) {
		return nil
	}
	block := &heap[heap_used]
	heap_used += need
	(^int)(block)^ = size
	return rawptr(uintptr(block) + 8)
}

@(export, link_name="__odin_n64_heap_resize")
odin_n64_heap_resize :: proc "c" (ptr: rawptr, size: int) -> rawptr {
	fresh := odin_n64_heap_alloc(size)
	if ptr != nil && fresh != nil {
		old := (^int)(uintptr(ptr) - 8)^
		intrinsics.mem_copy(fresh, ptr, min(old, size))
	}
	return fresh
}

@(export, link_name="__odin_n64_heap_free")
odin_n64_heap_free :: proc "c" (ptr: rawptr) {}

// Status as libdragon's entrypoint sets it: COP1 usable with 32 64-bit FPRs, as the O64 ABI needs, and 64-bit
// addressing in every mode.
@(private)
STATUS :: 0x2000_0000 | 0x0400_0000 | 0x0010_0000 | 0x80 | 0x40 | 0x20

@(private)
write_status :: asm(v: u32) [#volatile, #clobber memory] { mtc0 v, %c0_status }

@(private)
set_gp :: asm(p: rawptr) [#volatile] {
	move %gp, p
}

// The linker script's symbols. Zero-sized, so the code reaches them as %hi/%lo and not through $gp.
foreign {
	_gp: [0]u8
	__bss_start: [0]u8
	__bss_end: [0]u8
}

// The runtime's C-ABI main, which Odin reserves the name of, so the call is a template.
@(private)
call_main :: asm() [#volatile,
	#clobber %v0, #clobber %v1, #clobber %a0, #clobber %a1, #clobber %a2, #clobber %a3,
	#clobber %t0, #clobber %t1, #clobber %t2, #clobber %t3, #clobber %t4, #clobber %t5, #clobber %t6, #clobber %t7,
	#clobber %t8, #clobber %t9, #clobber %hi, #clobber %lo] {
	jal main
	nop
}

@(export, link_name="_start", link_section=".text.crtless_start")
start :: proc "c" () -> ! {
	set_gp(&_gp)
	write_status(STATUS)
	for p := uintptr(&__bss_start); p < uintptr(&__bss_end); p += 4 {
		intrinsics.volatile_store((^u32)(p), 0)
	}
	call_main()
	odin_n64_abort()
}

compare :: proc(a, b: []u8) -> bool {
	return string(a) == string(b)
}

main :: proc() {
	numbers := make([dynamic]int)
	for i in 0..<100 {
		append(&numbers, i)
	}
	a := []u8{1, 2, 3}
	b := []u8{1, 2, 3}
	total := 0
	for n in numbers {
		total += n
	}
	if total == 4950 && compare(a, b) {
		runtime.print_string("ODIN_N64_CRTLESS:HEAP_MEMCMP_WRITE:PASS\n")
	} else {
		runtime.print_string("ODIN_N64_CRTLESS:FAIL\n")
	}
	panic("ODIN_N64_CRTLESS:PANIC")
}
