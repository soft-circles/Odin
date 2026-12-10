package n64_function_sections

@(export)
called :: proc "c" (x: u32) -> u32 {
	return x * 3 + 1
}

@(export)
unused :: proc "c" (x: u32) -> u32 {
	return x * 5 + 7
}

@(export, link_section=".text.hot")
placed :: proc "c" (x: u32) -> u32 {
	return called(x) + 2
}

@(export)
dispatch :: proc "c" (selector, x: u32) -> u32 {
	switch selector {
	case 0: return x * x + 1
	case 1: return x >> 3 ~ 0x1234
	case 2: return x / 7
	case 3: return x * 13 - 5
	case 4: return x % 11 + x
	case 5: return (x << 5) | 9
	}
	return x
}
