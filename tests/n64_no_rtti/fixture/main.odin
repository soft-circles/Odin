package n64_no_rtti

import "core:mem"
import "core:strconv/decimal"

_ :: mem
_ :: decimal

Kind :: enum u8 {
	A = 3,
	B = 7,
	C = 11,
}

Pair :: struct {
	key:   u16,
	value: f64,
}

@(export)
c_printf :: proc "c" (format: cstring, #c_vararg args: ..any) {
}

@(export)
call_c_printf :: proc "c" (x: i32) {
	c_printf("%d", x)
}

@(export)
count_i32 :: proc "contextless" (args: ..any) -> int {
	n := 0
	for a in args {
		switch a.id {
		case i32:
			n += int((^i32)(a.data)^)
		case string:
			n += len((^string)(a.data)^)
		}
	}
	return n
}

@(export)
box_arguments :: proc "contextless" (x: i32) -> int {
	return count_i32(x, "four", f32(1))
}

@(export)
sum_kinds :: proc "contextless" () -> int {
	s := 0
	for k in Kind {
		s += int(k)
	}
	return s
}

@(export)
largest_kind :: proc "contextless" () -> Kind {
	largest := Kind.A
	for k in Kind {
		largest = max(largest, k)
	}
	return largest
}

@(export)
sum_set :: proc "contextless" (set: bit_set[Kind]) -> int {
	s := 0
	for k in set {
		s += int(k)
	}
	return s
}

@(export)
make_pairs :: proc "c" (allocator: mem.Allocator, length: int) -> #soa[]Pair {
	context = {}
	pairs, _ := make(#soa[]Pair, length, allocator)
	return pairs
}
