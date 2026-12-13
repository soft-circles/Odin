package n64_no_rtti_type_info_of

@(export)
size_from_type_info :: proc "contextless" () -> int {
	return type_info_of(i32).size
}
