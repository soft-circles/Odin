package n64_by_value_params_rom

import "base:runtime"

// Fixture-local logging only; this compiler test has no Odin64 dependency.
foreign import dragon "system:dragon"
@(default_calling_convention="c")
foreign dragon {
	debugf :: proc(msg: cstring, #c_vararg args: ..any) ---
}

#assert(ODIN_OS == .N64)

// Three 8-byte slots: passed in $4-$6 as a value.
Mid :: struct {
	words: [3]u64,
}

// Eight 8-byte slots: wider than O64's four argument registers, so an Odin procedure takes it through a pointer.
Big :: struct {
	words: [8]u64,
}

// Over 4 KB: the caller's copy only lives on the stack for its call.
Huge :: struct {
	words: [1024]u64,
}

g_mid:  Mid
g_big:  Big
g_huge: Huge

failures: int

check :: proc(name: cstring, got, want: u64) {
	if got != want {
		debugf("ODIN_N64_BY_VALUE_FAIL:%s got %lu want %lu\n", name, u32(got), u32(want))
		failures += 1
	}
}

// A parameter keeps the value it had at the call, whatever the procedure writes to the caller's variable.
mid_sees_write :: proc(mid: Mid) -> u64 {
	g_mid.words[0] = 99
	return mid.words[0]
}

big_sees_write :: proc(big: Big) -> u64 {
	g_big.words[0] = 99
	return big.words[0]
}

big_sees_write_through :: proc(big: Big, p: ^Big) -> u64 {
	p.words[7] = 99
	return big.words[7]
}

huge_sees_write :: proc(huge: Huge) -> u64 {
	g_huge.words[1023] = 99
	return huge.words[1023]
}

huge_recurse :: proc(huge: Huge, depth: int) -> u64 {
	if depth == 0 {
		return huge.words[0]
	}
	g_huge.words[0] += 1
	return huge.words[0] + huge_recurse(g_huge, depth - 1)
}

mutate :: proc() -> u64 {
	g_big.words[0] = 7
	return 1
}

take_two :: proc(big: Big, x: u64) -> u64 {
	return big.words[0]*10 + x
}

mutate_mid :: proc() -> u64 {
	g_mid.words[0] = 7
	return 1
}

take_two_mid :: proc(mid: Mid, x: u64) -> u64 {
	return mid.words[0]*10 + x
}

main :: proc() {
	runtime.print_string("ODIN_N64_BY_VALUE_START\n")
	g_mid = {}
	check("mid parameter", #force_no_inline mid_sees_write(g_mid), 0)

	g_big = {}
	check("big parameter", #force_no_inline big_sees_write(g_big), 0)

	g_big = {}
	check("big parameter through a pointer", #force_no_inline big_sees_write_through(g_big, &g_big), 0)

	local: Big
	check("big local", #force_no_inline big_sees_write_through(local, &local), 0)

	g_huge = {}
	check("huge parameter", #force_no_inline huge_sees_write(g_huge), 0)

	g_huge = {}
	check("huge recursion", #force_no_inline huge_recurse(g_huge, 3), 0+1+2+3)

	// Operands are read left to right: `g_big` is read before `mutate` writes it.
	g_big = {}
	check("evaluation order", #force_no_inline take_two(g_big, #force_no_inline mutate()), 1)

	// A 24-byte struct goes in registers, and is read before `mutate_mid` writes it too.
	g_mid = {}
	check("evaluation order in registers", #force_no_inline take_two_mid(g_mid, #force_no_inline mutate_mid()), 1)

	if failures == 0 {
		debugf("ODIN_N64_BY_VALUE_PASS\n")
	}
	debugf("ODIN_N64_BY_VALUE_DONE\n")
}
