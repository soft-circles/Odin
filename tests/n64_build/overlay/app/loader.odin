#+build n64
package overlay_app

import "base:intrinsics"
import embedder "../../../n64_embedder"

// A minimal stand-in for libdragon's rompak, DragonFS and dlfcn: it finds a file in the ROM's DragonFS, unpacks the
// DSO1 module n64dso wrote (LZ4 blobs, DCA5 headers), resolves its imports from the ROM's MSYM table, applies its
// R_MIPS_32, R_MIPS_26, R_MIPS_HI16 and R_MIPS_LO16 relocations and runs its constructors. Anything else fails.

ROM_BASE :: uintptr(0xB000_0000)

TOC_MAGIC :: 0x544F_4330
MSYM_MAGIC :: 0x4D53_594D
DSO_MAGIC :: 0x4453_4F31
SYMBOL_ABSOLUTE :: 0x4000_0000

R_MIPS_32 :: 2
R_MIPS_26 :: 4
R_MIPS_HI16 :: 5
R_MIPS_LO16 :: 6

DCACHE_LINE :: 16
ICACHE_LINE :: 32

dcache_hit_wb_inv_line :: asm(p: rawptr) { cache 0x15, [p] }
icache_hit_inv_line    :: asm(p: rawptr) { cache 0x10, [p] }

Module :: struct {
	resident:    []u8,
	syms:        u32,
	num_syms:    u32,
	num_imports: u32,
	values:      []u32,
}

fail :: proc(reason: string) -> bool {
	embedder.log("ODIN_N64_OVERLAY:FAIL:")
	embedder.log(reason)
	embedder.log("\n")
	return false
}

rom_read :: proc(dst: []u8, offset: u32) {
	for i in 0..<u32(len(dst)) {
		at := offset + i
		word := intrinsics.volatile_load((^u32)(ROM_BASE + uintptr(at &~ 3)))
		dst[i] = u8(word >> (24 - 8*(at & 3)))
	}
}

rom_u32 :: proc(offset: u32) -> u32 {
	b: [4]u8
	rom_read(b[:], offset)
	return be32(b[:], 0)
}

be32 :: proc(b: []u8, at: u32) -> u32 {
	return u32(b[at])<<24 | u32(b[at+1])<<16 | u32(b[at+2])<<8 | u32(b[at+3])
}

cstr :: proc(b: []u8, at: u32) -> string {
	end := at
	for end < u32(len(b)) && b[end] != 0 {
		end += 1
	}
	return string(b[at:end])
}

rompak_find :: proc(suffix: string) -> (offset, size: u32, ok: bool) {
	toc: u32
	for i in u32(0)..<1024 {
		if rom_u32(0x1000 + i*16) == TOC_MAGIC {
			toc = 0x1000 + i*16
			break
		}
	}
	if toc == 0 {
		return 0, 0, fail("no rompak TOC")
	}
	counts := rom_u32(toc + 12)
	entry_size, entries := counts >> 16, counts & 0xFFFF
	if entry_size <= 8 || entry_size > 256 {
		return 0, 0, fail("rompak entry size")
	}
	entry: [256]u8
	for i in 0..<entries {
		rom_read(entry[:entry_size], toc + 16 + i*entry_size)
		name := cstr(entry[:entry_size], 8)
		if len(name) >= len(suffix) && name[len(name)-len(suffix):] == suffix {
			return be32(entry[:], 0), be32(entry[:], 4), true
		}
	}
	return 0, 0, fail("rompak has no file ending in the suffix")
}

dfs_find :: proc(dfs: u32, path: string) -> (offset, size: u32, ok: bool) {
	root: [26]u8
	rom_read(root[:], dfs)
	if be32(root[:], 4) != 0xFFFF_FFFF || cstr(root[:], 12) != "DragonFS 2.1" {
		return 0, 0, fail("no DragonFS root")
	}
	lookup := dfs + be32(root[:], 8)
	files, paths := rom_u32(lookup), dfs + rom_u32(lookup + 4)
	name: [256]u8
	for i in 0..<files {
		entry := lookup + 8 + i*16
		path_ofs := rom_u32(entry + 4)
		length := path_ofs >> 20
		if length != u32(len(path)) + 1 {
			continue
		}
		rom_read(name[:length], paths + (path_ofs & 0xF_FFFF))
		if string(name[:len(path)]) == path {
			return dfs + rom_u32(entry + 8), rom_u32(entry + 12), true
		}
	}
	return 0, 0, fail("DragonFS has no such file")
}

leb128 :: proc(b: []u8, at: ^u32) -> (value: u32) {
	for shift: u32 = 0; ; shift += 7 {
		c := b[at^]
		at^ += 1
		value |= u32(c & 0x7F) << shift
		if c < 0x80 {
			return
		}
	}
}

lz4_length :: proc(src: []u8, s: ^int, n: int) -> (int, bool) {
	n := n
	if n != 15 {
		return n, true
	}
	for s^ < len(src) {
		c := src[s^]
		s^ += 1
		n += int(c)
		if c != 255 {
			return n, true
		}
	}
	return 0, false
}

lz4_decode :: proc(src, dst: []u8) -> bool {
	s, d := 0, 0
	for s < len(src) {
		token := src[s]
		s += 1
		literals := lz4_length(src, &s, int(token >> 4)) or_return
		if s + literals > len(src) || d + literals > len(dst) {
			return false
		}
		copy(dst[d:d+literals], src[s:s+literals])
		s += literals
		d += literals
		if s == len(src) {
			break
		}
		if s + 2 > len(src) {
			return false
		}
		back := int(src[s]) | int(src[s+1])<<8
		s += 2
		match := lz4_length(src, &s, int(token & 15)) or_return
		match += 4
		if back == 0 || back > d || d + match > len(dst) {
			return false
		}
		for _ in 0..<match {
			dst[d] = dst[d-back]
			d += 1
		}
	}
	return d == len(dst)
}

unpack_blob :: proc(file, offset, size: u32) -> (out: []u8, ok: bool) {
	packed := make([]u8, size)
	defer delete(packed)
	rom_read(packed, file + offset)
	if size < 8 || string(packed[:4]) != "DCA5" || (packed[4] >> 4) & 3 != 1 {
		return nil, fail("DSO blob is not an LZ4 DCA5 asset")
	}
	at := u32(5)
	compressed := leb128(packed, &at)
	decompressed := leb128(packed, &at)
	_ = leb128(packed, &at)
	at += (offset + at) & 1
	out = make_aligned([]u8, decompressed, 32)
	if uintptr(raw_data(out)) & 31 != 0 || at + compressed > size || !lz4_decode(packed[at:at+compressed], out) {
		return nil, fail("DSO blob does not decompress")
	}
	return out, true
}

msym_find :: proc(table: []u8, count: u32, name: string) -> (u32, bool) {
	for i in 0..<count {
		if cstr(table, be32(table, i*12)) == name {
			return be32(table, i*12 + 4), true
		}
	}
	return 0, false
}

module_export :: proc(m: Module, name: string) -> (u32, bool) {
	for i in m.num_imports + 1..<m.num_syms {
		if cstr(m.resident, be32(m.resident, m.syms + i*12)) == name {
			return m.values[i], true
		}
	}
	return 0, false
}

relocate :: proc(prog: uintptr, prog_size: u32, relocs: []u8, values: []u32) -> bool {
	count := u32(len(relocs) / 8)
	for i in 0..<count {
		offset, info := be32(relocs, i*8), be32(relocs, i*8 + 4)
		if offset + 4 > prog_size || info & 0xFF_FFFF >= u32(len(values)) {
			return fail("relocation out of range")
		}
		target := (^u32)(prog + uintptr(offset))
		v := intrinsics.unaligned_load(target)
		sym := values[info & 0xFF_FFFF]
		switch info >> 24 {
		case R_MIPS_32:
			v += sym
		case R_MIPS_26:
			addr := (v & 0x3FF_FFFF) << 2 + sym
			v = (v & 0xFC00_0000) | ((addr & 0xFFF_FFFC) >> 2)
		case R_MIPS_HI16:
			j := i + 1
			for j < count && be32(relocs, j*8 + 4) >> 24 != R_MIPS_LO16 {
				j += 1
			}
			if j == count {
				return fail("unpaired R_MIPS_HI16")
			}
			if be32(relocs, j*8) + 4 > prog_size {
				return fail("relocation out of range")
			}
			lo := intrinsics.unaligned_load((^u32)(prog + uintptr(be32(relocs, j*8))))
			addr := (v & 0xFFFF) << 16 + u32(i32(i16(lo & 0xFFFF))) + sym
			v = (v & 0xFFFF_0000) | ((addr + 0x8000) >> 16)
		case R_MIPS_LO16:
			v = (v & 0xFFFF_0000) | ((v + sym) & 0xFFFF)
		case:
			return fail("unsupported relocation type")
		}
		intrinsics.unaligned_store(target, v)
	}
	return true
}

flush_code :: proc(addr: uintptr, size: u32) {
	for p := addr &~ (DCACHE_LINE-1); p < addr + uintptr(size); p += DCACHE_LINE {
		dcache_hit_wb_inv_line(rawptr(p))
	}
	for p := addr &~ (ICACHE_LINE-1); p < addr + uintptr(size); p += ICACHE_LINE {
		icache_hit_inv_line(rawptr(p))
	}
}

load_module :: proc(path: string) -> (m: Module, ok: bool) {
	dfs, _ := rompak_find(".dfs") or_return
	msym, _ := rompak_find(".msym") or_return
	if rom_u32(msym) != MSYM_MAGIC {
		return m, fail("no MSYM table")
	}
	table := make([]u8, rom_u32(msym + 4))
	rom_read(table, msym + 12)
	symbols := rom_u32(msym + 8)

	file, _ := dfs_find(dfs, path) or_return
	if rom_u32(file) != DSO_MAGIC {
		return m, fail("not a DSO1 module")
	}
	m.resident = unpack_blob(file, rom_u32(file + 4), rom_u32(file + 8)) or_return
	temp := unpack_blob(file, rom_u32(file + 12), rom_u32(file + 16)) or_return
	defer delete(temp)

	r := m.resident
	m.syms, m.num_syms, m.num_imports = be32(r, 0x14), be32(r, 0x18), be32(r, 0x1C)
	relocs, num_relocs := be32(r, 0x20), be32(r, 0x24)
	prog_offset, prog_size := be32(r, 0x28), be32(r, 0x2C)
	if m.syms + m.num_syms*12 > u32(len(r)) || prog_offset + prog_size > u32(len(r)) ||
	   relocs + num_relocs*8 > u32(len(temp)) {
		return m, fail("DSO module header out of range")
	}
	prog := uintptr(raw_data(r)) + uintptr(prog_offset)

	m.values = make([]u32, m.num_syms)
	for i in 0..<m.num_syms {
		value, info := be32(r, m.syms + i*12 + 4), be32(r, m.syms + i*12 + 8)
		if i >= 1 && i <= m.num_imports {
			found: bool
			m.values[i], found = msym_find(table, symbols, cstr(temp, be32(r, m.syms + i*12)))
			if !found {
				return m, fail("import missing from the ROM's MSYM table")
			}
		} else {
			m.values[i] = value if info & SYMBOL_ABSOLUTE != 0 else value + u32(prog)
		}
	}
	relocate(prog, prog_size, temp[relocs:relocs + num_relocs*8], m.values) or_return
	flush_code(prog, prog_size)

	if ctors, found := module_export(m, "__CTOR_LIST__"); found {
		for p := uintptr(ctors); (^u32)(p)^ != 0; p -= 4 {
			(cast(proc "c" ())rawptr(uintptr((^u32)(p)^)))()
		}
	}
	return m, true
}
