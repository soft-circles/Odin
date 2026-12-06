package n64_aggregate_align

Vec4 :: [4]f32
Mat4 :: matrix[4, 4]f32
Vec4_FP :: struct { i: [4]i16, f: [4]u16 }
Mat4_FP :: struct #align(16) { m: [4]Vec4_FP }
Columns :: [4]Vec4

columns :: #force_inline proc "contextless" (m: Mat4) -> Columns { return transmute(Columns)m }
from_columns :: #force_inline proc "contextless" (c: Columns) -> Mat4 { return transmute(Mat4)c }

to_fixed :: #force_inline proc "contextless" (m: Mat4, rows: int) -> (out: Mat4_FP) {
	c := columns(m)
	for y in 0 ..< 4 {
		for x in 0 ..< rows {
			fixed := u32(i32(c[y][x] * 65536))
			out.m[y].i[x] = i16(fixed >> 16)
			out.m[y].f[x] = u16(fixed)
		}
	}
	return
}

@(export) mat4_to_fixed :: proc "contextless" (m: Mat4) -> Mat4_FP { return to_fixed(m, 4) }

@(export) store_fixed :: proc "contextless" (dst: [^]Mat4_FP, i: int, m: Mat4) { dst[i] = mat4_to_fixed(m) }

@(export) mat4_mul :: proc "contextless" (a, b: Mat4) -> Mat4 {
	x, y := columns(a), columns(b)
	out: Columns
	for i in 0 ..< 4 {
		for j in 0 ..< 4 {
			out[j][i] = x[0][i] * y[j][0] + x[1][i] * y[j][1] + x[2][i] * y[j][2] + x[3][i] * y[j][3]
		}
	}
	return from_columns(out)
}

@(export) mul_into :: proc "contextless" (dst: ^Mat4, a, b: ^Mat4) { dst^ = mat4_mul(a^, b^) }

Particle :: struct { pos_a: [3]i16, size_a: i8, flag_a: i8, pos_b: [3]i16, size_b: i8, flag_b: i8, color_a, color_b: [4]u8 }

@(export) write_particles :: proc "contextless" (dst: [^]Particle, src: [^]Particle, count: int) {
	for i in 0 ..< count {
		encoded: Particle
		encoded.pos_a, encoded.size_a = src[i].pos_a, src[i].size_a
		encoded.pos_b, encoded.size_b = src[i].pos_b, src[i].size_b
		encoded.color_a, encoded.color_b = src[i].color_a, src[i].color_b
		(^[3]u64)(&dst[i])^ = transmute([3]u64)encoded
	}
}
