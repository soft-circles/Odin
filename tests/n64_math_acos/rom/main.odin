package n64_math_acos

import "base:runtime"
import "core:math"

// Fixture-local logging only; this compiler test has no Odin64 dependency.
foreign import dragon "system:dragon"
@(default_calling_convention="c")
foreign dragon {
	debugf :: proc(msg: cstring, #c_vararg args: ..any) ---
}

#assert(ODIN_OS == .N64)
#assert(ODIN_ENDIAN == .Big)

Case :: struct {
	x, acos, asin: f64,
}

// Reference values from a correctly rounded libm. Each input reaches a different branch of the fdlibm code:
// |x| < 0.5, 0.5 <= |x| < 0.975, |x| >= 0.975, and the exact |x| == 1 cases.
cases := [?]Case{
	{ 0.0,       1.5707963267948966,    0.0                 },
	{ 0.25,      1.318116071652818,     0.25268025514207865 },
	{-0.25,      1.8234765819369751,   -0.25268025514207865 },
	{ 0.5,       1.0471975511965976,    0.5235987755982988  },
	{-0.5,       2.0943951023931957,   -0.5235987755982988  },
	{ 0.9,       0.45102681179626236,   1.1197695149986342  },
	{-0.9,       2.6905658417935308,   -1.1197695149986342  },
	{ 0.99,      0.1415394733244273,    1.4292568534704693  },
	{-0.99,      3.000053180265366,    -1.4292568534704693  },
	{ 0.999999,  0.0014142136802445852, 1.5693821131146521  },
	{-0.999999,  3.1401784399095485,   -1.5693821131146521  },
	{ 1.0,       0.0,                   1.5707963267948966  },
	{-1.0,       3.141592653589793,    -1.5707963267948966  },
}

failures: int

// Within two ulps of the reference; a zero reference must match exactly. NaN fails.
close :: proc(got, want: f64) -> bool {
	return abs(got - want) <= 4.5e-16 * abs(want)
}

report :: proc(name: cstring, x, got, want: f64) {
	xb, gb, wb := transmute(u64)x, transmute(u64)got, transmute(u64)want
	debugf("ODIN_N64_MATH_ACOS_FAIL:%s x=0x%08lx%08lx got 0x%08lx%08lx want 0x%08lx%08lx\n", name,
	       u32(xb >> 32), u32(xb), u32(gb >> 32), u32(gb), u32(wb >> 32), u32(wb))
	failures += 1
}

check_f64 :: proc() {
	for c in cases {
		if got := math.acos(c.x); !close(got, c.acos) { report("acos_f64", c.x, got, c.acos) }
		if got := math.asin(c.x); !close(got, c.asin) { report("asin_f64", c.x, got, c.asin) }
	}
}

// The f32 overloads widen to the f64 routine; check that they round to the f32 of the reference.
check_f32 :: proc() {
	for c in cases {
		x := f32(c.x)
		if f64(x) != c.x { continue }
		if got := math.acos(x); got != f32(c.acos) { report("acos_f32", c.x, f64(got), c.acos) }
		if got := math.asin(x); got != f32(c.asin) { report("asin_f32", c.x, f64(got), c.asin) }
	}
}

main :: proc() {
	runtime.print_string("ODIN_N64_MATH_ACOS_START\n")
	check_f64()
	check_f32()
	if failures == 0 {
		debugf("ODIN_N64_MATH_ACOS_PASS\n")
	}
	debugf("ODIN_N64_MATH_ACOS_DONE\n")
}
