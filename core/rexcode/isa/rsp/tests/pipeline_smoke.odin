// rexcode  ·  Brendan Punsky (dotbmp@github), original author

package rexcode_rsp_tests

// End-to-end RSP pipeline tests: encode -> decode -> print round-trips
// over scalar core, vector ALU (with element selector), vector L/S,
// and branch label inference.

import "core:fmt"
import "core:os"
import "core:strings"
import rsp "../"

@(private="file") rpasses   := 0
@(private="file") rfailures := 0

@(private="file")
ok :: proc(name: string, cond: bool) {
	if cond {
		fmt.printfln("  [ok]   %s", name)
		rpasses += 1
	} else {
		fmt.printfln("  [FAIL] %s", name)
		rfailures += 1
	}
}

@(private="file")
eq_word :: proc(name: string, got, want: u32) {
	if got == want {
		fmt.printfln("  [ok]   %-26s %08x", name, got)
		rpasses += 1
	} else {
		fmt.printfln("  [FAIL] %-26s got=%08x want=%08x", name, got, want)
		rfailures += 1
	}
}

@(private="file")
eq_str :: proc(name, got, want: string) {
	if got == want {
		fmt.printfln("  [ok]   %s", name)
		rpasses += 1
	} else {
		fmt.printfln("  [FAIL] %s", name)
		fmt.printfln("    got:  %q", got)
		fmt.printfln("    want: %q", want)
		rfailures += 1
	}
}

@(private="file")
load_be :: proc(buf: []u8, offset: u32) -> u32 {
	return  (u32(buf[offset+0]) << 24) | (u32(buf[offset+1]) << 16) |
			(u32(buf[offset+2]) <<  8) |  u32(buf[offset+3])
}

run_rsp_pipeline_tests :: proc() {
	fmt.println()
	fmt.println("=== N64 RSP pipeline spot checks ===")

	code:   [256]u8
	relocs: [dynamic]rsp.Relocation
	errors: [dynamic]rsp.Error
	defer delete(relocs)
	defer delete(errors)

	// ---- 1. Scalar core encode + byte check + decode round-trip ---------
	{
		clear(&relocs); clear(&errors)
		for i in 0..<len(code) { code[i] = 0 }

		insts := []rsp.Instruction{
			rsp.inst_r_r_r(.ADD,  rsp.T0, rsp.T1, rsp.T2),
			rsp.inst_r_r_i(.ADDIU,rsp.T0, rsp.T1, 100),
			rsp.inst_r_m  (.LW,   rsp.T0, rsp.mem(rsp.SP, 16)),
			rsp.inst_none (.NOP),
		}
		byte_count, success := rsp.encode(insts, nil, code[:], &relocs, &errors)
		ok      ("scalar: encode success",  success)
		eq_word ("scalar: ADD word",        load_be(code[:], 0),  0x012A4020)
		eq_word ("scalar: ADDIU word",      load_be(code[:], 4),  0x25280064)
		eq_word ("scalar: LW word",         load_be(code[:], 8),  0x8FA80010)
		eq_word ("scalar: NOP word",        load_be(code[:], 12), 0x00000000)

		d_insts:  [dynamic]rsp.Instruction
		d_info:   [dynamic]rsp.Instruction_Info
		d_labels: [dynamic]rsp.Label_Definition
		defer delete(d_insts)
		defer delete(d_info)
		defer delete(d_labels)
		clear(&errors)
		dbyte_count, dsuccess := rsp.decode(code[:byte_count], nil, &d_insts, &d_info, &d_labels, &errors)
		ok("scalar: decode success", dsuccess)
		ok("scalar: 4 insts",        len(d_insts) == 4)
		ok("scalar[0] ADD",          d_insts[0].mnemonic == .ADD)
		ok("scalar[3] NOP",          d_insts[3].mnemonic == .NOP)

		// Printer:
		text := rsp.aprint(d_insts[:], d_info[:], d_labels[:],
						   nil, nil, nil, context.temp_allocator)
		eq_str("scalar: print",
			   text,
			   "    add t0, t1, t2\n    addiu t0, t1, 100\n    lw t0, 16(sp)\n    nop\n")
	}

	// ---- 2. Vector ALU: VMULF $v0, $v1, $v2[3] --------------------------
	//   bits: 0x4A000000 (op=0x12 | CO=1 | funct=0 VMULF)
	//   vd=0 (bits 10-6 = 0), vs=1 (bits 15-11 = 1 << 11 = 0x800),
	//   vt=2 (bits 20-16 = 2 << 16 = 0x20000), element=3 (bits 24-21 = 3 << 21 = 0x600000)
	//   word = 0x4A000000 | 0x600000 | 0x20000 | 0x800 | 0 = 0x4A620800
	{
		clear(&relocs); clear(&errors)
		for i in 0..<len(code) { code[i] = 0 }
		insts := []rsp.Instruction{
			rsp.inst_v_v_v(.VMULF, rsp.VR0, rsp.VR1, rsp.VR2, 3),
		}
		byte_count, success := rsp.encode(insts, nil, code[:], &relocs, &errors)
		ok     ("vu: encode",   success)
		eq_word("vu: VMULF",    load_be(code[:], 0), 0x4A620800)

		d_insts:  [dynamic]rsp.Instruction
		d_info:   [dynamic]rsp.Instruction_Info
		d_labels: [dynamic]rsp.Label_Definition
		defer delete(d_insts)
		defer delete(d_info)
		defer delete(d_labels)
		clear(&errors)
		dbyte_count, dsuccess := rsp.decode(code[:byte_count], nil, &d_insts, &d_info, &d_labels, &errors)
		ok("vu: decode",       dsuccess)
		ok("vu: VMULF mnem",   d_insts[0].mnemonic == .VMULF)
		i0 := d_insts[0]
		ok("vu: vd=$v0",       i0.ops[0].reg == rsp.VR0)
		ok("vu: vs=$v1",       i0.ops[1].reg == rsp.VR1)
		ok("vu: vt=$v2",       i0.ops[2].reg == rsp.VR2)
		ok("vu: elem=3",       i0.ops[2].element == 3)

		text := rsp.aprint(d_insts[:], d_info[:], d_labels[:],
						   nil, nil, nil, context.temp_allocator)
		eq_str("vu: print",
			   text,
			   "    vmulf $v00, $v01, $v02.q1\n")
	}

	// ---- 2b. MPEG-1's VU ops round-trip ---------------------------------
	//   vmacq $v31 = 0x4A0007CB; vrndp16 $v00, $v29, 8 = 0x4B1D0802 (vs = 1);
	//   vrndn $v25, $v14 = 0x4A0E064A (vs = 0). The masks fix the fields
	//   rsp.inc writes as constants, so other values of them do not decode.
	{
		clear(&relocs); clear(&errors)
		for i in 0..<len(code) { code[i] = 0 }
		insts := []rsp.Instruction{
			rsp.inst_vmacq(rsp.VR31),
			rsp.inst_vrndp16(rsp.VR0, rsp.VR29, 8),
			rsp.inst_vrndn(rsp.VR25, rsp.VR14),
		}
		byte_count, success := rsp.encode(insts, nil, code[:], &relocs, &errors)
		ok     ("mpeg1: encode",  success)
		eq_word("mpeg1: VMACQ",   load_be(code[:], 0), 0x4A0007CB)
		eq_word("mpeg1: VRNDP16", load_be(code[:], 4), 0x4B1D0802)
		eq_word("mpeg1: VRNDN",   load_be(code[:], 8), 0x4A0E064A)

		d_insts:  [dynamic]rsp.Instruction
		d_info:   [dynamic]rsp.Instruction_Info
		d_labels: [dynamic]rsp.Label_Definition
		defer delete(d_insts)
		defer delete(d_info)
		defer delete(d_labels)
		clear(&errors)
		_, dsuccess := rsp.decode(code[:byte_count], nil, &d_insts, &d_info, &d_labels, &errors)
		ok("mpeg1: decode", dsuccess && len(d_insts) == 3)
		if len(d_insts) == 3 {
			ok("mpeg1: VMACQ one operand",  d_insts[0].mnemonic == .VMACQ && d_insts[0].operand_count == 1 && d_insts[0].ops[0].reg == rsp.VR31)
			ok("mpeg1: VRNDP16 mnem",       d_insts[1].mnemonic == .VRNDP16)
			ok("mpeg1: VRNDP16 vt=$v29.e0", d_insts[1].ops[1].reg == rsp.VR29 && d_insts[1].ops[1].element == 8)
			ok("mpeg1: VRNDN mnem",         d_insts[2].mnemonic == .VRNDN && d_insts[2].ops[1].reg == rsp.VR14)
		}
		text := rsp.aprint(d_insts[:], d_info[:], d_labels[:],
						   nil, nil, nil, context.temp_allocator)
		eq_str("mpeg1: print",
			   text,
			   "    vmacq $v31\n    vrndp16 $v00, $v29, 8\n    vrndn $v25, $v14\n")

		for word in ([?]u32{0x4A01000B, 0x4A001002}) {
			bytes := [4]u8{u8(word >> 24), u8(word >> 16), u8(word >> 8), u8(word)}
			clear(&d_insts); clear(&d_info); clear(&d_labels); clear(&errors)
			_, bad := rsp.decode(bytes[:], nil, &d_insts, &d_info, &d_labels, &errors)
			ok(fmt.tprintf("mpeg1: %08x (vmacq vs=1, vrndp vs=2) does not decode", word), !bad)
		}
	}

	// ---- 2c. rsph264's raw fields round-trip ----------------------------
	//   vmov $v08, 0, $v00, 0 = 0x4A000233 (vs 0, element 0);
	//   luv $v01, 15, 0, s0 = 0xCA013F80 (element 15); jalr ra, t9 = 0x0320F809.
	{
		clear(&relocs); clear(&errors)
		for i in 0..<len(code) { code[i] = 0 }
		insts := []rsp.Instruction{
			rsp.inst_vmov(rsp.VR8, rsp.VR0, rsp.VR0, 0),
			rsp.inst_v_vmem(.LUV, rsp.VR1, rsp.vmem(rsp.S0, 15, 0)),
			rsp.inst_jalr(rsp.RA, rsp.T9),
		}
		byte_count, success := rsp.encode(insts, nil, code[:], &relocs, &errors)
		ok     ("h264: encode", success)
		eq_word("h264: VMOV",   load_be(code[:], 0), 0x4A000233)
		eq_word("h264: LUV",    load_be(code[:], 4), 0xCA013F80)
		eq_word("h264: JALR",   load_be(code[:], 8), 0x0320F809)

		d_insts:  [dynamic]rsp.Instruction
		d_info:   [dynamic]rsp.Instruction_Info
		d_labels: [dynamic]rsp.Label_Definition
		defer delete(d_insts)
		defer delete(d_info)
		defer delete(d_labels)
		clear(&errors)
		_, dsuccess := rsp.decode(code[:byte_count], nil, &d_insts, &d_info, &d_labels, &errors)
		ok("h264: decode", dsuccess && len(d_insts) == 3)
		text := rsp.aprint(d_insts[:], d_info[:], d_labels[:],
						   nil, nil, nil, context.temp_allocator)
		eq_str("h264: print",
			   text,
			   "    vmov $v08, 0, $v00, 0\n    luv $v01, 15, 0, s0\n    jalr ra, t9\n")
	}

	// ---- 3. Vector load: LQV $v04, 0, 256, t0 ----------------------------
	//   bits: 0xC8002000 (LQV)
	//   base=$t0=8 (bits 25-21 = 8 << 21 = 0x01000000), vt=4 (bits 20-16 = 4 << 16 = 0x40000),
	//   element=0 (bits 10-7 = 0), offset=16 (bits 6-0 = 16 = 0x10; 16 quads = 256 bytes)
	//   word = 0xC8002000 | 0x01000000 | 0x40000 | 0 | 0x10 = 0xC9042010
	{
		clear(&relocs); clear(&errors)
		for i in 0..<len(code) { code[i] = 0 }
		insts := []rsp.Instruction{
			rsp.inst_v_vmem(.LQV, rsp.VR4, rsp.vmem(rsp.T0, 0, 16)),
		}
		byte_count, success := rsp.encode(insts, nil, code[:], &relocs, &errors)
		ok     ("vls: encode",   success)
		eq_word("vls: LQV",      load_be(code[:], 0), 0xC9042010)

		d_insts:  [dynamic]rsp.Instruction
		d_info:   [dynamic]rsp.Instruction_Info
		d_labels: [dynamic]rsp.Label_Definition
		defer delete(d_insts)
		defer delete(d_info)
		defer delete(d_labels)
		clear(&errors)
		dbyte_count, dsuccess := rsp.decode(code[:byte_count], nil, &d_insts, &d_info, &d_labels, &errors)
		ok("vls: decode",       dsuccess)
		ok("vls: LQV mnem",     d_insts[0].mnemonic == .LQV)
		i0 := d_insts[0]
		ok("vls: vt=$v4",       i0.ops[0].reg == rsp.VR4)
		ok("vls: vmem.base=$t0",  i0.ops[1].vmem.base == rsp.T0)
		ok("vls: vmem.element=0", i0.ops[1].vmem.element == 0)
		ok("vls: vmem.offset=16", i0.ops[1].vmem.offset == 16)

		text := rsp.aprint(d_insts[:], d_info[:], d_labels[:],
						   nil, nil, nil, context.temp_allocator)
		eq_str("vls: print",
			   text,
			   "    lqv $v04, 0, 256, t0\n")
	}

	// ---- 4. Branch + label inference -------------------------------------
	{
		clear(&relocs); clear(&errors)
		for i in 0..<len(code) { code[i] = 0 }

		ld_in: [dynamic]rsp.Label_Definition
		defer delete(ld_in)
		append(&ld_in, rsp.Label_Definition(0))

		insts := []rsp.Instruction{
			rsp.inst_none(.NOP),
			rsp.inst_r_r_i(.ADDIU, rsp.T0, rsp.T0, 1),
			rsp.inst_branch2(.BNE, rsp.T0, rsp.ZERO, 0),
			rsp.inst_none(.NOP),
		}
		byte_count, success := rsp.encode(insts, ld_in[:], code[:], &relocs, &errors)
		ok("br: encode", success)
		eq_word("br: BNE word", load_be(code[:], 8), 0x1500FFFD)

		d_insts:  [dynamic]rsp.Instruction
		d_info:   [dynamic]rsp.Instruction_Info
		d_labels: [dynamic]rsp.Label_Definition
		defer delete(d_insts)
		defer delete(d_info)
		defer delete(d_labels)
		clear(&errors)
		dbyte_count, dsuccess := rsp.decode(code[:byte_count], nil, &d_insts, &d_info, &d_labels, &errors)
		ok("br: decode", dsuccess)
		ok("br: 1 label inferred", len(d_labels) == 1)
		ok("br: label at byte 0",  int(d_labels[0]) == 0)

		text := rsp.aprint(d_insts[:], d_info[:], d_labels[:],
						   nil, nil, nil, context.temp_allocator)
		eq_str("br: print",
			   text,
			   ".L0:\n    nop\n    addiu t0, t0, 1\n    bne t0, zero, .L0\n    nop\n")
	}

	// ---- 5. COP2 control move + CP0 named register ----------------------
	{
		clear(&relocs); clear(&errors)
		for i in 0..<len(code) { code[i] = 0 }

		// CFC2 $t0, VCO   (VCO is hw 0 of REG_VC class -> rd=0)
		// bits = 0x48400000, rt=8 << 16, rd=0 -> word = 0x48480000
		insts := []rsp.Instruction{
			rsp.Instruction{
				mnemonic = .CFC2,
				operand_count = 2,
				length = 4,
				ops = {rsp.op_reg(rsp.T0), rsp.op_reg(rsp.VCO), {}, {}},
			},
		}
		byte_count, success := rsp.encode(insts, nil, code[:], &relocs, &errors)
		ok("cop2c: encode",   success)
		eq_word("cop2c: CFC2",load_be(code[:], 0), 0x48480000)

		d_insts:  [dynamic]rsp.Instruction
		d_info:   [dynamic]rsp.Instruction_Info
		d_labels: [dynamic]rsp.Label_Definition
		defer delete(d_insts)
		defer delete(d_info)
		defer delete(d_labels)
		clear(&errors)
		dbyte_count, dsuccess := rsp.decode(code[:byte_count], nil, &d_insts, &d_info, &d_labels, &errors)
		ok("cop2c: decode",   dsuccess)
		ok("cop2c: CFC2 mnem",d_insts[0].mnemonic == .CFC2)

		text := rsp.aprint(d_insts[:], d_info[:], d_labels[:],
						   nil, nil, nil, context.temp_allocator)
		eq_str("cop2c: print", text, "    cfc2 t0, COP2_CTRL_VCO\n")
	}

	// ---- 6. CP0 DMA register print --------------------------------------
	{
		clear(&relocs); clear(&errors)
		for i in 0..<len(code) { code[i] = 0 }
		// MTC0 $t0, $4 (SP_STATUS) -> rt=8, rd=4
		// bits = 0x40800000, rt << 16 = 0x80000, rd << 11 = 0x2000
		// word = 0x40800000 | 0x80000 | 0x2000 = 0x40882000
		insts := []rsp.Instruction{
			rsp.Instruction{
				mnemonic = .MTC0,
				operand_count = 2,
				length = 4,
				ops = {rsp.op_reg(rsp.T0), rsp.op_reg(rsp.Register(rsp.REG_CP0 | 4)), {}, {}},
			},
		}
		byte_count, success := rsp.encode(insts, nil, code[:], &relocs, &errors)
		ok("cp0: encode",     success)
		eq_word("cp0: MTC0",  load_be(code[:], 0), 0x40882000)

		d_insts:  [dynamic]rsp.Instruction
		d_info:   [dynamic]rsp.Instruction_Info
		d_labels: [dynamic]rsp.Label_Definition
		defer delete(d_insts)
		defer delete(d_info)
		defer delete(d_labels)
		clear(&errors)
		rsp.decode(code[:byte_count], nil, &d_insts, &d_info, &d_labels, &errors)

		text := rsp.aprint(d_insts[:], d_info[:], d_labels[:],
						   nil, nil, nil, context.temp_allocator)
		eq_str("cp0: print",  text, "    mtc0 t0, COP0_SP_STATUS\n")
	}

	fmt.println()
	fmt.printfln("==> pipeline: %d passed, %d failed", rpasses, rfailures)
	if rfailures > 0 { os.exit(1) }
}

// Silence unused-import warning when this file is the only one referencing
// strings.
_ :: strings.builder_make
