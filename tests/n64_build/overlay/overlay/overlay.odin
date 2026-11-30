#+build n64
package overlay

import "base:runtime"

// An Odin package built as a DSO module by -n64-dso. It carries its own copy of the runtime, has no entry point and
// reaches no data through $gp. It allocates through the heap the ROM links, keeps state between calls in its own
// .data and .bss, and compares strings with memcmp. Its context has no temporary arena.

calls: int
weights := [4]int{1, 2, 3, 4}

@(export, link_name="overlay_step")
overlay_step :: proc "c" (n: int) -> int {
	context = runtime.default_context()
	values := make([dynamic]int)
	defer delete(values)
	for i in 0..<n {
		append(&values, weights[i % len(weights)])
	}
	calls += 1
	total := 0
	for v in values {
		total += v
	}
	name := "overlay"
	if string(name[:4]) != "over" {
		return -1
	}
	// A module has no temporary arena of its own: the executable keeps the only one.
	if _, err := new(int, context.temp_allocator); err == nil {
		return -2
	}
	return total*10 + calls
}
