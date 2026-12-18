package proc_order

@(export)
a_first :: proc "c" () -> i32 {
	return 1
}

@(export)
a_second :: proc "c" () -> i32 {
	return 2
}
