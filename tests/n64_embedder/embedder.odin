#+build n64
package n64_embedder

import "base:intrinsics"

// The embedder the N64 ROM tests build with -no-crt and n64_embedder.sdk: it writes through the ISViewer that ares
// emulates, takes its heap from a static block, starts the CPU and FPU as libdragon's entrypoint does and stops in a
// loop. A ROM imports it and logs through log, log_decimal, log_hex and log_hex64; one that logs nothing itself imports
// it with @(require).

@(private)
ISVIEWER_LENGTH :: 0xB3FF_0014
@(private)
ISVIEWER_BUFFER :: 0xB3FF_0020
@(private)
ISVIEWER_SIZE :: 512

@(export, link_name="__odin_n64_write")
odin_n64_write :: proc "c" (data: rawptr, size: int) -> int {
	bytes := ([^]u8)(data)
	written := 0
	for written < size {
		n := min(size - written, ISVIEWER_SIZE)
		for i := 0; i < n; i += 4 {
			word: u32
			for j in 0..<4 {
				b := u32(i+j < n ? bytes[written+i+j] : 0)
				word |= b << u32(24 - 8*j)
			}
			intrinsics.volatile_store((^u32)(uintptr(ISVIEWER_BUFFER) + uintptr(i)), word)
		}
		intrinsics.volatile_store((^u32)(uintptr(ISVIEWER_LENGTH)), u32(n))
		written += n
	}
	return size
}

@(export, link_name="__odin_n64_abort")
odin_n64_abort :: proc "c" () -> ! {
	for {}
}

@(private, align=16)
heap: [1024 * 1024]u8
@(private)
heap_used: int

// Each block keeps its size in the 8 bytes before it, so a resize knows how much to copy. Freed blocks are not reused.
// Fresh blocks hold a non-zero pattern, as reused malloc blocks would, so the runtime's own zeroing stays tested.
@(export, link_name="__odin_n64_heap_alloc")
odin_n64_heap_alloc :: proc "c" (size: int) -> rawptr {
	if size < 0 || size > len(heap) {
		return nil
	}
	need := (size + 15) &~ 7
	if heap_used + need > len(heap) {
		return nil
	}
	block := &heap[heap_used]
	heap_used += need
	(^int)(block)^ = size
	for i in 8..<8 + size {
		heap[heap_used - need + i] = 0xA5
	}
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

log :: proc "contextless" (text: string) {
	odin_n64_write(raw_data(text), len(text))
}

log_decimal :: proc "contextless" (value: u64) {
	digits: [20]u8
	i := len(digits)
	v := value
	for {
		i -= 1
		digits[i] = '0' + u8(v % 10)
		v /= 10
		if v == 0 { break }
	}
	odin_n64_write(&digits[i], len(digits) - i)
}

log_hex64 :: proc "contextless" (value: u64) {
	log_hex(u32(value >> 32))
	log_hex(u32(value))
}

log_hex :: proc "contextless" (value: u32) {
	digits: [8]u8
	for i in 0..<8 {
		nibble := u8(value >> u32(28 - 4*i)) & 0xF
		digits[i] = nibble + ('0' if nibble < 10 else 'a' - 10)
	}
	odin_n64_write(&digits[0], len(digits))
}

// Status as libdragon's entrypoint sets it: COP1 usable with 32 64-bit FPRs, as the O64 ABI needs, and 64-bit
// addressing in every mode.
@(private)
STATUS :: 0x2000_0000 | 0x0400_0000 | 0x0010_0000 | 0x80 | 0x40 | 0x20

// FCR31 as libdragon's __init_cop1 sets it: denormals flush to zero, and invalid operations, divisions by zero and
// overflows trap.
@(private)
FCR31 :: 0x0100_0000 | 0x800 | 0x400 | 0x200

@(private)
write_status :: asm(v: u32) [#volatile, #clobber memory] {
	mtc0 v, %c0_status
	nop
	nop
	nop
	nop
}

@(private)
write_fcr31 :: asm(v: u32) [#volatile] { ctc1 v, %fcr31 }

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

foreign {
	@(link_name="__odin_n64_main") runtime_c_main :: proc "c" () -> i32 ---
}

@(export, link_name="_start", link_section=".text.crtless_start")
start :: proc "c" () -> ! {
	set_gp(&_gp)
	write_status(STATUS)
	write_fcr31(FCR31)
	for p := uintptr(&__bss_start); p < uintptr(&__bss_end); p += 4 {
		intrinsics.volatile_store((^u32)(p), 0)
	}
	runtime_c_main()
	odin_n64_abort()
}
