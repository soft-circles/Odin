#+build n64
#+private
package runtime

_HAS_RAND_BYTES :: false

when ODIN_NO_CRT {
	// A -no-crt ROM links no libc or libdragon, so the embedder defines these hooks; see N64_BUILD.md.
	@(default_calling_convention="c")
	foreign {
		// Writes size bytes of the runtime's diagnostics, such as a panic message, and returns how many it wrote.
		__odin_n64_write :: proc(data: rawptr, size: int) -> int ---
		// Stops the program after a panic or a failed assertion. It does not return.
		__odin_n64_abort :: proc() -> ! ---
	}

	_stderr_write :: proc "contextless" (data: []byte) -> (int, _OS_Errno) {
		written := __odin_n64_write(raw_data(data), len(data))
		if written < len(data) {
			return 0, -1
		}
		return written, 0
	}

	_exit :: proc "contextless" (code: int) -> ! {
		__odin_n64_abort()
	}

	when !ODIN_N64_EMBEDDER_MEM {
		// LLVM lowers comparisons of memory to memcmp calls, which procs.odin's -no-crt definitions do not cover.
		@(link_name="memcmp", linkage="strong", require)
		memcmp :: proc "c" (a, b: rawptr, n: int) -> i32 {
			x, y := ([^]byte)(a), ([^]byte)(b)
			for i := 0; i < n; i += 1 {
				if x[i] != y[i] {
					return i32(x[i]) - i32(y[i])
				}
			}
			return 0
		}
	}
} else {
	foreign import libc "system:c"
	foreign import dragon "system:dragon"

	@(default_calling_convention="c")
	foreign libc {
		@(link_name="write")
		_n64_write :: proc(fd: i32, data: rawptr, size: int) -> int ---
		abort :: proc() -> ! ---
	}

	@(default_calling_convention="c")
	foreign dragon {
		debug_init_emulog :: proc() -> bool ---
	}

	// libdragon's stderr returns EBADF until a debug channel is opened.
	_n64_emulog_ready: bool

	_stderr_write :: proc "contextless" (data: []byte) -> (int, _OS_Errno) {
		if !_n64_emulog_ready {
			_n64_emulog_ready = true
			debug_init_emulog()
		}
		written := _n64_write(2, raw_data(data), len(data))
		if written < len(data) {
			return 0, -1
		}
		return written, 0
	}

	_exit :: proc "contextless" (code: int) -> ! {
		// libdragon's abort shows its crash screen and logs the failure.
		abort()
	}
}
