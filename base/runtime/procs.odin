package runtime

// With -no-crt on N64, true leaves memcpy, memmove, memset, bzero and memcmp to the embedder; see N64_BUILD.md.
ODIN_N64_EMBEDDER_MEM :: ODIN_OS == .N64 && #config(ODIN_N64_EMBEDDER_MEM, false)

when ODIN_NO_CRT && ODIN_OS == .Windows {
	foreign import lib "system:NtDll.lib"
	
	@(private="file")
	@(default_calling_convention="system")
	foreign lib {
		RtlMoveMemory :: proc(dst, s: rawptr, length: int) ---
		RtlFillMemory :: proc(dst: rawptr, length: int, fill: i32) ---
	}
	
	@(link_name="memset", linkage="strong", require)
	memset :: proc "c" (ptr: rawptr, val: i32, len: int) -> rawptr {
		RtlFillMemory(ptr, len, val)
		return ptr
	}
	@(link_name="memmove", linkage="strong", require)
	memmove :: proc "c" (dst, src: rawptr, len: int) -> rawptr {
		RtlMoveMemory(dst, src, len)
		return dst
	}
	@(link_name="memcpy", linkage="strong", require)
	memcpy :: proc "c" (dst, src: rawptr, len: int) -> rawptr {
		RtlMoveMemory(dst, src, len)
		return dst
	}
} else when ODIN_NO_CRT && ODIN_OS == .N64 && ODIN_N64_EMBEDDER_MEM {
	// The embedder defines memcpy, memmove, memset, bzero and memcmp; see N64_BUILD.md. Nothing here takes one of
	// their link names, so the embedder's may be "naked" procs.
	@(default_calling_convention="none")
	foreign _ {
		@(link_name="llvm.memset.p0.i32")
		_llvm_memset :: proc(dst: rawptr, val: byte, len: int, #const is_volatile: bool) ---
	}

	memset :: proc "c" (ptr: rawptr, val: i32, #any_int len: int) -> rawptr {
		if ptr != nil && len != 0 {
			_llvm_memset(ptr, byte(val), len, false)
		}
		return ptr
	}
} else when ODIN_NO_CRT || (ODIN_OS != .Orca && (ODIN_ARCH == .wasm32 || ODIN_ARCH == .wasm64p32)) {
	// NOTE: on wasm, calls to these procs are generated (by LLVM) with type `i32` instead of `int`.
	//
	// NOTE: `#any_int` is also needed, because calls that we generate (and package code)
	//       will be using `int` and need to be converted.
	int_t :: i32 when ODIN_ARCH == .wasm64p32 else int

	@(link_name="memset", linkage="strong", require)
	memset :: proc "c" (ptr: rawptr, val: i32, #any_int len: int_t) -> rawptr {
		if ptr != nil && len != 0 {
			b := byte(val)
			p := ([^]byte)(ptr)
			for i := int_t(0); i < len; i += 1 {
				p[i] = b
			}
		}
		return ptr
	}

	@(link_name="bzero", linkage="strong", require)
	bzero :: proc "c" (ptr: rawptr, #any_int len: int_t) -> rawptr {
		if ptr != nil && len != 0 {
			p := ([^]byte)(ptr)
			for i := int_t(0); i < len; i += 1 {
				p[i] = 0
			}
		}
		return ptr
	}

	@(link_name="memmove", linkage="strong", require)
	memmove :: proc "c" (dst, src: rawptr, #any_int len: int_t) -> rawptr {
		d, s := ([^]byte)(dst), ([^]byte)(src)
		if d == s || len == 0 {
			return dst
		}
		if d > s && uintptr(d)-uintptr(s) < uintptr(len) {
			for i := len-1; i >= 0; i -= 1 {
				d[i] = s[i]
			}
			return dst
		}

		if s > d && uintptr(s)-uintptr(d) < uintptr(len) {
			for i := int_t(0); i < len; i += 1 {
				d[i] = s[i]
			}
			return dst
		}
		return memcpy(dst, src, len)
	}
	@(link_name="memcpy", linkage="strong", require)
	memcpy :: proc "c" (dst, src: rawptr, #any_int len: int_t) -> rawptr {
		d, s := ([^]byte)(dst), ([^]byte)(src)
		if d != s {
			for i := int_t(0); i < len; i += 1 {
				d[i] = s[i]
			}
		}
		return d
		
	}
} else {
	memset :: proc "c" (ptr: rawptr, val: i32, len: int) -> rawptr {
		if ptr != nil && len != 0 {
			b := byte(val)
			p := ([^]byte)(ptr)
			for i := 0; i < len; i += 1 {
				p[i] = b
			}
		}
		return ptr
	}
}
