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

Shade :: enum i16 {
	Dark  = -5,
	Light = 20,
}

Empty :: enum u8 {}

Many0 :: enum u8 {
	A = 0,
	B = 10,
}

Many1 :: enum u8 {
	A = 1,
	B = 11,
}

Many2 :: enum u8 {
	A = 2,
	B = 12,
}

Many3 :: enum u8 {
	A = 3,
	B = 13,
}

Many4 :: enum u8 {
	A = 4,
	B = 14,
}

Many5 :: enum u8 {
	A = 5,
	B = 15,
}

Many6 :: enum u8 {
	A = 6,
	B = 16,
}

Many7 :: enum u8 {
	A = 7,
	B = 17,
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

@(export)
assert_i32 :: proc "contextless" (a: any) -> i32 {
	return (&a.(i32))^
}

@(export)
cast_i32 :: proc "contextless" (a: any) -> i32 {
	return a.(i32)
}

@(export)
try_i32 :: proc "contextless" (a: any) -> (i32, bool) {
	v, ok := a.(i32)
	return v, ok
}

@(export)
measure :: proc "contextless" (a: any) -> int {
	switch v in a {
	case i32:
		return int(v)
	case string:
		return len(v)
	}
	return -1
}

@(export)
sum_shades :: proc "contextless" () -> int {
	s := 0
	for shade in Shade {
		s += int(shade)
	}
	for _ in Empty {
		s += 1
	}
	return s
}

@(export)
range_many_twice :: proc "contextless" () -> int {
	s := 0
	for e in Many0 { s += int(e) }
	for e in Many0 { s -= int(e) }
	for e in Many1 { s += int(e) }
	for e in Many1 { s -= int(e) }
	for e in Many2 { s += int(e) }
	for e in Many2 { s -= int(e) }
	for e in Many3 { s += int(e) }
	for e in Many3 { s -= int(e) }
	for e in Many4 { s += int(e) }
	for e in Many4 { s -= int(e) }
	for e in Many5 { s += int(e) }
	for e in Many5 { s -= int(e) }
	for e in Many6 { s += int(e) }
	for e in Many6 { s -= int(e) }
	for e in Many7 { s += int(e) }
	for e in Many7 { s -= int(e) }
	return s
}
