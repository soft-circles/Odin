package n64_by_value_params

// Eight 8-byte slots: wider than O64's four argument registers, so an Odin procedure takes it through a pointer.
Big :: struct {
	words: [8]u64,
}

// Three 8-byte slots: fits $4-$6, so it is passed as a value and needs no copy.
Mid :: struct {
	a, b, c: u64,
}

g_big: Big
g_mid: Mid

@(export)
writes_global :: proc "contextless" (big: Big) -> u64 {
	g_big.words[0] = 99
	return big.words[0]
}

@(export)
reads_only :: proc "contextless" (big: Big) -> u64 {
	return big.words[0] + big.words[7]
}

@(export)
writes_global_mid :: proc "contextless" (mid: Mid) -> u64 {
	g_mid.a = 99
	return mid.a
}

@(export)
mutate :: proc "contextless" () -> u64 {
	g_big.words[0] = 7
	return 1
}

@(export)
take_two :: proc "contextless" (big: Big, x: u64) -> u64 {
	return big.words[0] + x
}

@(export)
call_writes_global :: proc "contextless" () -> u64 {
	return #force_no_inline writes_global(g_big)
}

@(export)
call_reads_only :: proc "contextless" () -> u64 {
	return #force_no_inline reads_only(g_big)
}

@(export)
call_writes_global_mid :: proc "contextless" () -> u64 {
	return #force_no_inline writes_global_mid(g_mid)
}

@(export)
call_evaluation_order :: proc "contextless" () -> u64 {
	return #force_no_inline take_two(g_big, #force_no_inline mutate())
}

@(export)
mutate_mid :: proc "contextless" () -> u64 {
	g_mid.a = 7
	return 1
}

@(export)
take_two_mid :: proc "contextless" (mid: Mid, x: u64) -> u64 {
	return mid.a + x
}

@(export)
call_evaluation_order_mid :: proc "contextless" () -> u64 {
	return #force_no_inline take_two_mid(g_mid, #force_no_inline mutate_mid())
}
