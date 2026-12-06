#+build n64
package overlay_app

import embedder "../../../n64_embedder"

// Loads the Odin overlay that -n64-dso built into the ROM's DragonFS with loader.odin and calls it twice.

main :: proc() {
	module, ok := load_module("overlay.dso")
	if !ok {
		return
	}
	address, found := module_export(module, "overlay_step")
	if !found {
		embedder.log("ODIN_N64_OVERLAY:FAIL:overlay_step\n")
		return
	}
	step := cast(proc "c" (n: int) -> int)rawptr(uintptr(address))
	// weights 1,2,3,4 repeated over 10 values sum to 23; the second digit counts the calls.
	first := step(10)
	second := step(10)
	if first == 231 && second == 232 {
		embedder.log("ODIN_N64_OVERLAY:PASS\n")
	} else {
		embedder.log("ODIN_N64_OVERLAY:FAIL:results\n")
	}
}
