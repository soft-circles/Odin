package proc_order

@(export)
b_first :: proc "c" () -> i32 {
	return 3
}

@(export)
b_second :: proc "c" () -> i32 {
	return 4
}
