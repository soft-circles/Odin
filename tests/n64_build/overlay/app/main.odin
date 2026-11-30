#+build n64
package overlay_app

import "base:runtime"

// Loads the Odin overlay that -n64-dso built into the ROM's filesystem and calls it twice through libdragon's dlfcn.

foreign import dragon "system:dragon"
@(default_calling_convention="c")
foreign dragon {
	dfs_init :: proc(base: u32) -> i32 ---
	dlopen   :: proc(filename: cstring, mode: i32) -> rawptr ---
	dlsym    :: proc(handle: rawptr, symbol: cstring) -> rawptr ---
}

main :: proc() {
	if dfs_init(0) != 0 {
		runtime.print_string("ODIN_N64_OVERLAY:FAIL:dfs_init\n")
		return
	}
	handle := dlopen("rom:/overlay.dso", 0)
	step := cast(proc "c" (n: int) -> int)dlsym(handle, "overlay_step")
	if handle == nil || step == nil {
		runtime.print_string("ODIN_N64_OVERLAY:FAIL:dlopen\n")
		return
	}
	// weights 1,2,3,4 repeated over 10 values sum to 23; the second digit counts the calls.
	first := step(10)
	second := step(10)
	if first == 231 && second == 232 {
		runtime.print_string("ODIN_N64_OVERLAY:PASS\n")
	} else {
		runtime.print_string("ODIN_N64_OVERLAY:FAIL:results\n")
	}
}
