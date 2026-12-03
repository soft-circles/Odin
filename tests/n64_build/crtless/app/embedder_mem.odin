#+build n64
package crtless

import "base:intrinsics"
import "base:runtime"

EMBEDDER_MEM :: runtime.ODIN_N64_EMBEDDER_MEM

// With -define:ODIN_N64_EMBEDDER_MEM=true the runtime defines no memcpy, memmove, memset, bzero or memcmp, so the
// embedder does. Each counts its calls, so the check below sees that the program's libcalls, runtime.memset and
// direct calls reach them. memcpy and memset are plain loops, which LLVM does not turn into calls to themselves, and
// all five link in a section of the app's choosing.
Mem_Proc :: enum {
	Memcpy,
	Memmove,
	Memset,
	Bzero,
	Memcmp,
}

@(private)
mem_calls: [Mem_Proc]int

when EMBEDDER_MEM {
	@(export, link_name="memcpy", link_section=".text.crtless_mem")
	embedder_memcpy :: proc "c" (dst, src: rawptr, n: int) -> rawptr {
		mem_calls[.Memcpy] += 1
		d, s := ([^]u8)(dst), ([^]u8)(src)
		for i in 0..<n {
			d[i] = s[i]
		}
		return dst
	}

	@(export, link_name="memmove", link_section=".text.crtless_mem")
	embedder_memmove :: proc "c" (dst, src: rawptr, n: int) -> rawptr {
		mem_calls[.Memmove] += 1
		d, s := ([^]u8)(dst), ([^]u8)(src)
		if uintptr(d) < uintptr(s) {
			for i in 0..<n {
				intrinsics.volatile_store(&d[i], s[i])
			}
		} else {
			for i := n - 1; i >= 0; i -= 1 {
				intrinsics.volatile_store(&d[i], s[i])
			}
		}
		return dst
	}

	@(export, link_name="memset", link_section=".text.crtless_mem")
	embedder_memset :: proc "c" (ptr: rawptr, val: i32, n: int) -> rawptr {
		mem_calls[.Memset] += 1
		p := ([^]u8)(ptr)
		for i in 0..<n {
			p[i] = u8(val)
		}
		return ptr
	}

	@(export, link_name="bzero", link_section=".text.crtless_mem")
	embedder_bzero :: proc "c" (ptr: rawptr, n: int) {
		mem_calls[.Bzero] += 1
		p := ([^]u8)(ptr)
		for i in 0..<n {
			intrinsics.volatile_store(&p[i], 0)
		}
	}

	@(export, link_name="memcmp", link_section=".text.crtless_mem")
	embedder_memcmp :: proc "c" (a, b: rawptr, n: int) -> i32 {
		mem_calls[.Memcmp] += 1
		x, y := ([^]u8)(a), ([^]u8)(b)
		for i in 0..<n {
			if x[i] != y[i] {
				return i32(x[i]) - i32(y[i])
			}
		}
		return 0
	}

	@(default_calling_convention="c")
	foreign {
		bzero :: proc(ptr: rawptr, n: int) ---
		memcmp :: proc(a, b: rawptr, n: int) -> i32 ---
	}
} else {
	bzero :: proc "c" (ptr: rawptr, n: int) {
		intrinsics.mem_zero(ptr, n)
	}

	memcmp :: proc "c" (a, b: rawptr, n: int) -> i32 {
		return i32(runtime.memory_compare(a, b, n))
	}
}

// Copies, moves, fills and compares with lengths the compiler cannot see, so each becomes a call, and reports
// whether every one reached the embedder's procs and gave the right bytes.
check_embedder_mem :: proc() -> bool {
	n := intrinsics.volatile_load(&check_length)
	a, b: [32]u8
	for i in 0..<len(a) {
		a[i] = u8(i + 1)
	}
	intrinsics.mem_copy_non_overlapping(&b[0], &a[0], n)
	intrinsics.mem_copy(&a[1], &a[0], n - 1)
	same := string(a[2:n]) == string(b[1:n-1])
	intrinsics.mem_copy(&a[0], &a[1], n - 1)
	same &&= string(a[1:n-1]) == string(b[1:n-1])
	intrinsics.mem_zero(&b[0], n)
	zeroed := b[0] == 0 && b[n-1] == 0
	runtime.memset(&b[0], 0xAB, n)
	filled := b[0] == 0xAB && b[n-1] == 0xAB && b[n] == 0
	before := memcmp(&a[0], &b[0], n) < 0 && memcmp(&b[0], &b[0], n) == 0
	bzero(&b[0], n)
	cleared := b[0] == 0 && b[n-1] == 0
	for calls in mem_calls {
		if calls == 0 && EMBEDDER_MEM {
			return false
		}
	}
	return same && zeroed && filled && before && cleared
}

@(private)
check_length := 24
