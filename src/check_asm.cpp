#include <type_traits>

#include "check_asm_cfg.cpp"

// The element type of a table's register_codes: u16 for most tables, u32 for arm64,
// whose system-register codes need more than 16 bits. Code-matching paths carry codes
// at this type, so no table's codes are narrowed and two distinct codes never collide.
template <typename AsmCtx>
using AsmTableRegCode = typename std::decay<decltype(AsmCtx::register_codes[0])>::type;

template <typename AsmCtx, typename Register>
gb_internal AsmTableRegCode<AsmCtx> asm_register_code(AsmCtx *asm_ctx, Register r) {
	static_assert(std::is_unsigned<AsmTableRegCode<AsmCtx>>::value &&
	              sizeof(AsmTableRegCode<AsmCtx>) <= sizeof(AsmRegCode),
	              "AsmRegCode must hold every register code of every table");
	return asm_ctx->register_codes[r];
}

gb_internal bool rsp_is_target_sized_integer(Type *type); // check_asm_rsp.cpp

// Bit-width the operand's Odin type occupies in a register/immediate slot.
// Integers/floats/bools/pointers -> their size; #simd -> total vector width. 0 if unknown.
gb_internal i32 check_asm_operand_bit_width(Type *type) {
	if (type == nullptr || type == t_invalid) {
		return 0;
	}
	if (is_type_untyped(type)) {
		return -1;
	}
	if (is_type_internally_pointer_like(type)) {
		return asm_check_pointer_bits(); // a DMEM address under @(rsp), whatever the host's pointers are
	}
	if (asm_check_target_current.set && rsp_is_target_sized_integer(type)) {
		// int, uint, uintptr under @(rsp): rejected where the parameter is declared
		// (check_asm_rsp.cpp), and given the RSP's 32 bits here so that no host's width
		// adds errors of its own
		return asm_check_pointer_bits();
	}
	i64 sz = type_size_of(base_type(type));
	if (sz <= 0) {
		return 0;
	}
	return cast(i32)(sz * 8);
}

gb_internal bool check_asm_target_supports_label_memory_operand(void) {
	switch (asm_check_arch()) {
	case TargetArch_amd64:
		return true;
	}
	return false;
}

// Optional table hooks.
//
// A table opts in to one of these by declaring the member. The first overload is only
// viable when the member exists (its return type names it); the second takes `long`
// where the call passes `0`, so it loses whenever the first is viable. A table without
// the member therefore keeps the behaviour from before the hook existed, and needs no
// edit to keep compiling.

// bool memory_disp_range(Encoding const &form, OperandType slot, i64 *min_, i64 *max_) const;
//
// Returns true, with the inclusive bounds, when a constant displacement in memory slot
// `slot` of `form` must lie within [*min_, *max_]. Returning false means "no limit
// beyond the generic signed 32-bit check".
template <typename AsmCtx>
gb_internal auto asm_hook_memory_disp_range(AsmCtx *asm_ctx, typename AsmCtx::Encoding const &form,
                                            typename AsmCtx::OperandType slot, i64 *min_, i64 *max_, int)
	-> decltype(asm_ctx->memory_disp_range(form, slot, min_, max_)) {
	return asm_ctx->memory_disp_range(form, slot, min_, max_);
}
template <typename AsmCtx>
gb_internal bool asm_hook_memory_disp_range(AsmCtx *, typename AsmCtx::Encoding const &,
                                            typename AsmCtx::OperandType, i64 *, i64 *, long) {
	return false;
}

// bool immediate_range(Encoding const &form, OperandType slot, i64 *min_, i64 *max_) const;
//
// Returns true, with the inclusive bounds, when a constant in immediate slot `slot` of
// `form` must lie within [*min_, *max_]. When declared it replaces the generic width
// check for that slot, which accepts both the signed and the unsigned reading of the
// bit pattern (so 40000 and -1 both "fit" 16 bits). Returning false keeps that check.
template <typename AsmCtx>
gb_internal auto asm_hook_immediate_range(AsmCtx *asm_ctx, typename AsmCtx::Encoding const &form,
                                          typename AsmCtx::OperandType slot, i64 *min_, i64 *max_, int)
	-> decltype(asm_ctx->immediate_range(form, slot, min_, max_)) {
	return asm_ctx->immediate_range(form, slot, min_, max_);
}
template <typename AsmCtx>
gb_internal bool asm_hook_immediate_range(AsmCtx *, typename AsmCtx::Encoding const &,
                                          typename AsmCtx::OperandType, i64 *, i64 *, long) {
	return false;
}

// bool register_write_needs_clobber(Register r) const;
//
// Returns true when an explicit write to the literal register `r` (a %reg operand in a
// slot the matched form writes) must be covered by a pin to an output or scratch
// parameter, or by '#clobber'/'#preserve'. Registers are identified by register_codes,
// so a table that opts in must give every name of one physical register the same code.
// A table without the member never reports, and the registers in its tracked clobber
// set keep being clobbered implicitly.
template <typename AsmCtx>
gb_internal auto asm_hook_register_write_needs_clobber(AsmCtx *asm_ctx, typename AsmCtx::Register r, int)
	-> decltype(asm_ctx->register_write_needs_clobber(r)) {
	return asm_ctx->register_write_needs_clobber(r);
}
template <typename AsmCtx>
gb_internal bool asm_hook_register_write_needs_clobber(AsmCtx *, typename AsmCtx::Register, long) {
	return false;
}

// bool literal_register_width_agnostic() const;
//
// Returns true when a literal %reg carries no operand width: the slot, not the register
// name, says how much of the register the instruction uses. A literal register of a
// width-agnostic integer file (integer_reg_width_is_exact() == false) may then fill a
// narrower integer slot, e.g. a 32-bit slot on a 64-bit register file, and a literal
// float register (register_is_float) may fill a float slot of any width, e.g. a 32-bit
// single view of a 64-bit FPR, even when float_reg_width_is_exact(). Parameters are still
// compared by their Odin type. A table without the member types a literal register at
// reg_size() and compares that, as before.
template <typename AsmCtx>
gb_internal auto asm_hook_literal_register_width_agnostic(AsmCtx *asm_ctx, int)
	-> decltype(asm_ctx->literal_register_width_agnostic()) {
	return asm_ctx->literal_register_width_agnostic();
}
template <typename AsmCtx>
gb_internal bool asm_hook_literal_register_width_agnostic(AsmCtx *, long) {
	return false;
}

// bool implicit_register_writes_are_full_width() const;
//
// Returns true when every implicit write of a tracked register (a form's implicit_wr)
// defines the whole register, so a later explicit full-width read of it (the link
// register after a call that writes it implicitly, say) sees it defined. A table without
// the member records no width for implicit writes, and such a read reports that only the
// low 0 bits are defined.
template <typename AsmCtx>
gb_internal auto asm_hook_implicit_register_writes_are_full_width(AsmCtx *asm_ctx, int)
	-> decltype(asm_ctx->implicit_register_writes_are_full_width()) {
	return asm_ctx->implicit_register_writes_are_full_width();
}
template <typename AsmCtx>
gb_internal bool asm_hook_implicit_register_writes_are_full_width(AsmCtx *, long) {
	return false;
}

// char const *operand_value_reject_reason(u16 mnemonic, int op, i64 value) const;
//
// Returns nullptr when the constant `value` is acceptable for explicit operand `op` of
// `mnemonic`, or a reason, phrased to follow "immediate <value>", when the instruction
// rejects that particular value although it fits the slot (a reserved encoding, say).
// Asked only for operands that are constant integers once a form has matched.
template <typename AsmCtx>
gb_internal auto asm_hook_operand_value_reject_reason(AsmCtx *asm_ctx, u16 mnemonic, int op, i64 value, int)
	-> decltype(asm_ctx->operand_value_reject_reason(mnemonic, op, value)) {
	return asm_ctx->operand_value_reject_reason(mnemonic, op, value);
}
template <typename AsmCtx>
gb_internal char const *asm_hook_operand_value_reject_reason(AsmCtx *, u16, int, i64, long) {
	return nullptr;
}

// char const *register_unavailable_reason(String const &name) const;
//
// Returns nullptr, or why the register `name` (without its '%'), which is not in the
// table, cannot be named in a template, phrased to follow "Register %<name> ". The
// unknown-register error then reports that instead of a did-you-mean list. A table
// without the member reports every name it lacks as unknown.
template <typename AsmCtx>
gb_internal auto asm_hook_register_unavailable_reason(AsmCtx *asm_ctx, String const &name, int)
	-> decltype(asm_ctx->register_unavailable_reason(name)) {
	return asm_ctx->register_unavailable_reason(name);
}
template <typename AsmCtx>
gb_internal char const *asm_hook_register_unavailable_reason(AsmCtx *, String const &, long) {
	return nullptr;
}

// char const *literal_register_reject_reason_in_body(Register r, bool noreorder_body) const;
//
// Returns nullptr, or why the literal register `r`, which is in the table, cannot be
// named here, phrased to follow "Register %<name> ". `noreorder_body` is true while the
// body of a #noreorder template is checked (asm_check_noreorder_body). A table without
// the member accepts every register it has.
template <typename AsmCtx>
gb_internal auto asm_hook_literal_register_reject_reason_in_body(AsmCtx *asm_ctx, typename AsmCtx::Register r, bool noreorder_body, int)
	-> decltype(asm_ctx->literal_register_reject_reason_in_body(r, noreorder_body)) {
	return asm_ctx->literal_register_reject_reason_in_body(r, noreorder_body);
}
template <typename AsmCtx>
gb_internal char const *asm_hook_literal_register_reject_reason_in_body(AsmCtx *, typename AsmCtx::Register, bool, long) {
	return nullptr;
}

// u8 delay_slot_flags(u16 mnemonic, Clobber const &clobber) const;
// char const *delay_slot_multiword_reason(u16 mnemonic, i64 const *imm) const;
//
// Delay slots of a #noreorder template (MIPS only; check_asm_cfg_build). The first
// returns AsmDelaySlotFlag bits for the matched form: whether the next instruction
// is its delay slot, runs on the taken path only (branch-likely), or is followed by a
// return (a linking call). The second returns why an instruction may assemble to more
// than one word and so cannot fill a slot, or nullptr; `imm` is its last operand's
// constant value, or nullptr when that is not a constant. A table without them has
// no delay slots.
template <typename AsmCtx>
gb_internal auto asm_hook_delay_slot_flags(AsmCtx *asm_ctx, u16 m, typename AsmCtx::Clobber const &clobber, int)
	-> decltype(asm_ctx->delay_slot_flags(m, clobber)) {
	return asm_ctx->delay_slot_flags(m, clobber);
}
template <typename AsmCtx>
gb_internal u8 asm_hook_delay_slot_flags(AsmCtx *, u16, typename AsmCtx::Clobber const &, long) {
	return 0;
}
template <typename AsmCtx>
gb_internal auto asm_hook_delay_slot_multiword_reason(AsmCtx *asm_ctx, u16 m, i64 const *imm, int)
	-> decltype(asm_ctx->delay_slot_multiword_reason(m, imm)) {
	return asm_ctx->delay_slot_multiword_reason(m, imm);
}
template <typename AsmCtx>
gb_internal char const *asm_hook_delay_slot_multiword_reason(AsmCtx *, u16, i64 const *, long) {
	return nullptr;
}

// bool register_is_float(Register r) const;
//
// Returns true when the literal register `r` belongs to a scalar floating-point file, so
// a 32/64-bit one is typed f32/f64 (float class) rather than u32/u64 (integer class).
// That type is what a float slot and a pin of an f32/f64 parameter are compared against.
// A table without the member types every 32/64-bit register as an unsigned integer.
template <typename AsmCtx>
gb_internal auto asm_hook_register_is_float(AsmCtx *asm_ctx, typename AsmCtx::Register r, int)
	-> decltype(asm_ctx->register_is_float(r)) {
	return asm_ctx->register_is_float(r);
}
template <typename AsmCtx>
gb_internal bool asm_hook_register_is_float(AsmCtx *, typename AsmCtx::Register, long) {
	return false;
}

// char const *literal_register_reject_reason(OperandType slot, Register r) const;
//
// Returns nullptr when the literal register `r` may fill register slot `slot`, or a
// description of what the slot needs, phrased to follow "it must be", when the slot's
// class and width alone would not tell (a coprocessor or HI/LO register typed as an
// integer reaching a general-purpose slot, say). Asked before the class and width
// comparison. A table without the member relies on that comparison alone.
template <typename AsmCtx>
gb_internal auto asm_hook_literal_register_reject_reason(AsmCtx *asm_ctx, typename AsmCtx::OperandType slot,
                                                         typename AsmCtx::Register r, int)
	-> decltype(asm_ctx->literal_register_reject_reason(slot, r)) {
	return asm_ctx->literal_register_reject_reason(slot, r);
}
template <typename AsmCtx>
gb_internal char const *asm_hook_literal_register_reject_reason(AsmCtx *, typename AsmCtx::OperandType,
                                                                typename AsmCtx::Register, long) {
	return nullptr;
}

// char const *pin_reject_reason(Register r) const;
//
// Returns nullptr when a parameter (input, output or scratch) may be pinned to `r`, or
// the reason it cannot, phrased to follow "cannot be pinned to %r:". A table without the
// member only rejects output pins to reg_is_non_allocateable registers.
template <typename AsmCtx>
gb_internal auto asm_hook_pin_reject_reason(AsmCtx *asm_ctx, typename AsmCtx::Register r, int)
	-> decltype(asm_ctx->pin_reject_reason(r)) {
	return asm_ctx->pin_reject_reason(r);
}
template <typename AsmCtx>
gb_internal char const *asm_hook_pin_reject_reason(AsmCtx *, typename AsmCtx::Register, long) {
	return nullptr;
}

// The hooks below serve @(rsp) templates (asm_tables_rsp.cpp); no CPU table has them.

// TargetArchKind table_arch() const; i32 table_pointer_bits() const;
//
// The architecture and pointer width the table checks for, which asm_check_arch and
// asm_check_pointer_bits report while it checks a template. A table without them is
// the build target's.
template <typename AsmCtx>
gb_internal auto asm_hook_table_arch(AsmCtx *asm_ctx, int) -> decltype(asm_ctx->table_arch()) {
	return asm_ctx->table_arch();
}
template <typename AsmCtx>
gb_internal TargetArchKind asm_hook_table_arch(AsmCtx *, long) {
	return build_context.metrics.arch;
}
template <typename AsmCtx>
gb_internal auto asm_hook_table_pointer_bits(AsmCtx *asm_ctx, int) -> decltype(asm_ctx->table_pointer_bits()) {
	return asm_ctx->table_pointer_bits();
}
template <typename AsmCtx>
gb_internal i32 asm_hook_table_pointer_bits(AsmCtx *, long) {
	return cast(i32)(build_context.metrics.ptr_size*8);
}

// i64 memory_disp_scale(Encoding const &form, OperandType slot) const;
//
// A constant displacement in memory slot `slot` must be a multiple of the returned
// value (a vector load/store's access size). A table without it imposes none.
template <typename AsmCtx>
gb_internal auto asm_hook_memory_disp_scale(AsmCtx *asm_ctx, typename AsmCtx::Encoding const &form,
                                            typename AsmCtx::OperandType slot, int)
	-> decltype(asm_ctx->memory_disp_scale(form, slot)) {
	return asm_ctx->memory_disp_scale(form, slot);
}
template <typename AsmCtx>
gb_internal i64 asm_hook_memory_disp_scale(AsmCtx *, typename AsmCtx::Encoding const &,
                                           typename AsmCtx::OperandType, long) {
	return 1;
}

// bool input_parameters_are_writable() const;
//
// True when a template may write an untied input, by name or through its pinned
// register: there is no caller that keeps using the value. A table without it rejects
// such writes (check_asm_input_parameter_write).
template <typename AsmCtx>
gb_internal auto asm_hook_input_parameters_are_writable(AsmCtx *asm_ctx, int)
	-> decltype(asm_ctx->input_parameters_are_writable()) {
	return asm_ctx->input_parameters_are_writable();
}
template <typename AsmCtx>
gb_internal bool asm_hook_input_parameters_are_writable(AsmCtx *, long) {
	return false;
}

// char const *unpinned_parameter_reason() const;
//
// Non-null when every parameter must be pinned to a register: the reason, reported
// against each one that is not.
template <typename AsmCtx>
gb_internal auto asm_hook_unpinned_parameter_reason(AsmCtx *asm_ctx, int)
	-> decltype(asm_ctx->unpinned_parameter_reason()) {
	return asm_ctx->unpinned_parameter_reason();
}
template <typename AsmCtx>
gb_internal char const *asm_hook_unpinned_parameter_reason(AsmCtx *, long) {
	return nullptr;
}

// char const *register_write_reject_reason(Register r) const;
//
// Non-null when no instruction may write the literal register `r`: the reason,
// phrased to follow "%r ".
template <typename AsmCtx>
gb_internal auto asm_hook_register_write_reject_reason(AsmCtx *asm_ctx, typename AsmCtx::Register r, int)
	-> decltype(asm_ctx->register_write_reject_reason(r)) {
	return asm_ctx->register_write_reject_reason(r);
}
template <typename AsmCtx>
gb_internal char const *asm_hook_register_write_reject_reason(AsmCtx *, typename AsmCtx::Register, long) {
	return nullptr;
}

// char const *mnemonic_unavailable_reason(String const &name) const;
//
// Non-null when `name`, which is not in the table, is an instruction of the
// architecture that a template may not use: the reason, phrased to follow "'name' ".
// The unknown-mnemonic error then reports that instead of a did-you-mean list.
template <typename AsmCtx>
gb_internal auto asm_hook_mnemonic_unavailable_reason(AsmCtx *asm_ctx, String const &name, int)
	-> decltype(asm_ctx->mnemonic_unavailable_reason(name)) {
	return asm_ctx->mnemonic_unavailable_reason(name);
}
template <typename AsmCtx>
gb_internal char const *asm_hook_mnemonic_unavailable_reason(AsmCtx *, String const &, long) {
	return nullptr;
}

// bool register_accepts_flag(Register r, String const &flag) const;
// char const *register_flag_reject_reason(OperandType slot, String const &flag) const;
//
// A literal register written with a `.flag` suffix (an RSP vector element, `%v01.q0`)
// is accepted when register_accepts_flag says so; a table without it allows flags on
// %flags only. Once a form matches, register_flag_reject_reason says whether the flag
// fits the slot: nullptr, or the reason, phrased to follow "'.flag' ".
template <typename AsmCtx>
gb_internal auto asm_hook_register_accepts_flag(AsmCtx *asm_ctx, typename AsmCtx::Register r, String const &flag, int)
	-> decltype(asm_ctx->register_accepts_flag(r, flag)) {
	return asm_ctx->register_accepts_flag(r, flag);
}
template <typename AsmCtx>
gb_internal bool asm_hook_register_accepts_flag(AsmCtx *, typename AsmCtx::Register, String const &, long) {
	return false;
}
template <typename AsmCtx>
gb_internal auto asm_hook_register_flag_reject_reason(AsmCtx *asm_ctx, typename AsmCtx::OperandType slot, String const &flag, int)
	-> decltype(asm_ctx->register_flag_reject_reason(slot, flag)) {
	return asm_ctx->register_flag_reject_reason(slot, flag);
}
template <typename AsmCtx>
gb_internal char const *asm_hook_register_flag_reject_reason(AsmCtx *, typename AsmCtx::OperandType, String const &, long) {
	return "is not a register flag";
}

// char const *register_missing_flag_reason(OperandType slot) const;
//
// Non-null when a literal register written without a `.flag` cannot fill `slot`
// (an RSP single-lane operand names its lane): the reason, phrased to follow
// "'mnemonic' operand-N %r ".
template <typename AsmCtx>
gb_internal auto asm_hook_register_missing_flag_reason(AsmCtx *asm_ctx, typename AsmCtx::OperandType slot, int)
	-> decltype(asm_ctx->register_missing_flag_reason(slot)) {
	return asm_ctx->register_missing_flag_reason(slot);
}
template <typename AsmCtx>
gb_internal char const *asm_hook_register_missing_flag_reason(AsmCtx *, typename AsmCtx::OperandType, long) {
	return nullptr;
}

// char const *memory_base_reject_reason(Register r) const;
//
// Non-null when the literal register `r` cannot be a memory operand's base: the
// reason, phrased to follow "A memory operand's base cannot be %r: it ". A table
// without it gets the width and class checks of check_asm_addr_register only.
template <typename AsmCtx>
gb_internal auto asm_hook_memory_base_reject_reason(AsmCtx *asm_ctx, typename AsmCtx::Register r, int)
	-> decltype(asm_ctx->memory_base_reject_reason(r)) {
	return asm_ctx->memory_base_reject_reason(r);
}
template <typename AsmCtx>
gb_internal char const *asm_hook_memory_base_reject_reason(AsmCtx *, typename AsmCtx::Register, long) {
	return nullptr;
}

gb_internal bool is_valid_asm_parameter_type(Type *type) {
	if (is_type_integer(type)) {
		// NOTE(bill): do not allow 128-bit integers
		return type_size_of(type) <= 8;
	}
	if (is_type_float(type)) {
		return true;
	}
	if (is_type_boolean(type)) {
		return true;
	}
	if (is_type_internally_pointer_like(type)) {
		return true;
	}
	if (is_type_simd_vector(type)) {
		return true;
	}
	return false;
}

gb_internal AsmRegClass check_asm_reg_class_from_type(Type *type) {
	if (is_type_integer(type)) {
		return AsmRegClass_Integer;
	}
	if (is_type_float(type)) {
		return AsmRegClass_Float;
	}
	if (is_type_boolean(type)) {
		return AsmRegClass_Integer;
	}
	if (is_type_internally_pointer_like(type)) {
		return AsmRegClass_Integer;
	}
	if (is_type_simd_vector(type)) {
		return AsmRegClass_Vector;
	}
	return AsmRegClass_Unknown;
}

// A proc, a global variable or a `foreign` symbol named in a MIPS template: a jump, call or address target the
// linker resolves, passed to the inline asm as an 's' operand.
gb_internal bool asm_entity_is_symbol(Entity *e) {
	if (e == nullptr) {
		return false;
	}
	switch (e->kind) {
	case Entity_Procedure:
		return true;
	case Entity_Variable:
		return e->Variable.is_global || e->Variable.is_foreign;
	}
	return false;
}

gb_internal AsmOperandKind determine_asm_operand_kind(Operand const *operand) {
	if (operand->mode == Addressing_Constant) {
		return AsmOperand_Immediate;
	}
	Ast *expr = operand->expr;
	switch (expr->kind) {
	case_ast_node(label, AsmLabelDecl, expr);
		return AsmOperand_Label;
	case_end;
	case_ast_node(reg, AsmRegister, expr);
		return AsmOperand_Register;
	case_end;
	case_ast_node(reg, AsmMemoryOperand, expr);
		return AsmOperand_Memory;
	case_end;
	case_ast_node(ident, Ident, expr);
		// TODO(bill): Is this correct?
		if (expr->tav.mode == Addressing_Constant) {
			return AsmOperand_Immediate;
		}
		Entity *e = entity_of_node(expr);
		if (e != nullptr && e->kind == Entity_Variable && (e->flags & EntityFlag_PolyConst) != 0) {
			return AsmOperand_Immediate;
		}
		if (asm_entity_is_symbol(e)) {
			return AsmOperand_Symbol;
		}
		return AsmOperand_Register;
	case_end;

	case_ast_node(ie, IndexExpr, expr);
		return AsmOperand_Lane;
	case_end;

	case_ast_node(be, BinaryExpr, expr);
		if (be->op.kind == Token_Add || be->op.kind == Token_Sub) {
			return AsmOperand_Symbol; // `symbol ± offset`, which the checker admits only so
		}
		return AsmOperand_RegisterShift;
	case_end;

	}
	return AsmOperand_Invalid;
}

gb_internal bool asm_operand_kind_fits(AsmOperandKind dst, AsmOperandKind src) {
	if (dst == src) {
		return true;
	}
	switch (dst) {
	case AsmOperand_Register_Or_Memory:
		return src == AsmOperand_Register || src == AsmOperand_Memory;
	case AsmOperand_RegisterShift:
		return src == AsmOperand_Register;
	case AsmOperand_JumpTarget:
		return src == AsmOperand_Label || src == AsmOperand_Symbol;
	}
	return false;
}

gb_internal bool asm_reg_class_compatible(AsmRegClass want, AsmRegClass got) {
	switch (want) {
	case AsmRegClass_Integer:
		return got == AsmRegClass_Integer;
	case AsmRegClass_Float:
	case AsmRegClass_Vector:
		// A scalar float uses only the low lane, so it is valid in any vector
		// register slot; a #simd vector matches the vector class exactly.
		return got == AsmRegClass_Vector || got == AsmRegClass_Float;
	case AsmRegClass_Mask:
		return got == AsmRegClass_Mask;
	}
	return true;
}

gb_internal void check_asm_pin_type_compat(AsmRegClass reg_class, i32 reg_w, Type *decl_type,
                                           Ast *at, String pin_name, String param_name) {
	if (reg_class == AsmRegClass_Unknown ||
	    reg_w == 0 ||
	    decl_type == nullptr || decl_type == t_invalid) {
		return;
	}
	AsmRegClass got_class = check_asm_reg_class_from_type(decl_type);
	i32         got_w     = check_asm_operand_bit_width(decl_type);

	if (!asm_reg_class_compatible(reg_class, got_class)) {
		error(at, "Parameter '%.*s' is pinned to %%%.*s, but its type is in the wrong register class for that register",
		      LIT(param_name), LIT(pin_name));
		return;
	}
	// got_w < 0 == untyped constant: skip. Otherwise the value must fit the register.
	if (got_w > 0 && got_w > reg_w) {
		error(at, "Parameter '%.*s' (%d-bit) is wider than its pinned register %%%.*s (%d-bit)",
		      LIT(param_name), cast(int)got_w, LIT(pin_name), cast(int)reg_w);
	}
}


// Collect param/immediate entities referenced anywhere in an operand expr (incl.
// nested memory sub-operands). Reads Ident.entity, which check_asm_instruction_operand
// populates during operand checking.
template <typename AsmCtx>
gb_internal void check_asm_collect_refs(AsmCtx *asm_ctx, PtrSet<Entity *> *refs, Ast *expr, u16 *touched_regs_, Array<AsmTableRegCode<AsmCtx>> *touched_codes_) {
	if (expr == nullptr) {
		return;
	}
	switch (expr->kind) {
	case Ast_Ident:
		if (expr->Ident.entity != nullptr) {
			ptr_set_add(refs, cast(Entity *)expr->Ident.entity);
		}
		return;
	case Ast_AsmRegister:
		// A literal %reg touches a physical register. A pinned scratch/immediate is
		// referenced in the body via its pinned register, not its identifier, so record
		// the bit; the unused check maps decl pins back through this mask.
		if (touched_regs_) *touched_regs_ |= asm_ctx->clobber_bit_for_reg_name(expr->AsmRegister.name.string);
		if (touched_codes_) {
			// Registers outside the tracked set have no bit; record their code so a pin
			// to one can still be matched (asm_decl_index_pinned_to_untracked_reg).
			auto r = asm_ctx->register_lookup(expr->AsmRegister.name.string);
			if (r) {
				array_add(touched_codes_, asm_register_code(asm_ctx, r));
			}
		}
		return;

	case Ast_AsmMemoryTerm: {
		auto *t = &expr->AsmMemoryTerm;
		check_asm_collect_refs(asm_ctx, refs, t->operand, touched_regs_, touched_codes_);
		check_asm_collect_refs(asm_ctx, refs, t->scale,   touched_regs_, touched_codes_);
		return;
	}

	case Ast_AsmMemoryOperand: {
		auto *m = &expr->AsmMemoryOperand;
		check_asm_collect_refs(asm_ctx, refs, m->segment_override, touched_regs_, touched_codes_);
		for (Ast *term : m->terms) {
			check_asm_collect_refs(asm_ctx, refs, term, touched_regs_, touched_codes_);
		}
		return;
	}
	case Ast_IndexExpr:
		check_asm_collect_refs(asm_ctx, refs, expr->IndexExpr.expr,  touched_regs_, touched_codes_);
		check_asm_collect_refs(asm_ctx, refs, expr->IndexExpr.index, touched_regs_, touched_codes_);
		return;

	case Ast_UnaryExpr:
		check_asm_collect_refs(asm_ctx, refs, expr->UnaryExpr.expr,  touched_regs_, touched_codes_);
		return;

	case Ast_BinaryExpr:
		check_asm_collect_refs(asm_ctx, refs, expr->BinaryExpr.left,  touched_regs_, touched_codes_);
		check_asm_collect_refs(asm_ctx, refs, expr->BinaryExpr.right, touched_regs_, touched_codes_);
		return;
	}
}
enum AsmMismatch : u8 {
	AsmMismatch_None,
	AsmMismatch_Size,      // register / vector width mismatch
	AsmMismatch_Class,     // register class mismatch
	AsmMismatch_ImmRange,  // constant immediate does not fit the slot width
	AsmMismatch_ImmType,   // non-integer constant where an integer immediate is required
	AsmMismatch_NamedReg,  // slot only a named hardware register can fill
	AsmMismatch_DispRange, // memory displacement outside the range the table declares for the slot
	AsmMismatch_ImmBounds, // constant immediate outside the range the table declares for the slot
	AsmMismatch_LiteralReg, // literal register the table says cannot fill the slot (literal_register_reject_reason)
};

// Does a constant immediate value fit a slot of `bits` width (0 == unconstrained)?
// Accepts either a signed or an unsigned interpretation of the bit pattern, which
// matches how the assembler treats imm fields (e.g. both 200 and -56 fit imm8).
gb_internal bool check_asm_immediate_value_fits(ExactValue ev, i32 bits, i32 *needed_, AsmMismatch *mismatch_) {
	if (ev.kind == ExactValue_Float || ev.kind == ExactValue_Rational) {
		// Try to convert it if possible to an integer
		ev = exact_value_to_integer(ev);
	}

	switch (ev.kind) {
	case ExactValue_Bool:
		// Encodes as 0 or 1; fits any immediate slot with a non-zero width.
		if (needed_) *needed_ = 1;
		return true;

	case ExactValue_Integer: {
		mp_int const *v = &ev.value_integer;
		i32 mag_bits = cast(i32)mp_count_bits(v);
		if (needed_) *needed_ = mag_bits;

		if (bits == 0) {
			// TODO(bill): is this a decent width?!
			bits = 64; // slot does not pin a width, just set a decent default
		}
		if (mp_iszero(v)) {
			return true;
		}
		if (!mp_isneg(v)) {
			// Non-negative: fits if the unsigned bit pattern is <= `bits` wide.
			if (mag_bits <= bits) {
				return true;
			}
		} else {
			// Negative: fits signed in `bits` iff mp_count_bits(-v - 1) <= bits-1.
			// (-v-1 ranges 0 .. 2^(bits-1)-1 for the representable negatives.)
			mp_int tmp = {};
			mp_init(&tmp);
			defer (mp_clear(&tmp));
			mp_neg(v, &tmp);         // tmp = -v  (positive magnitude)
			mp_sub_d(&tmp, 1, &tmp); // tmp = -v - 1
			i32 nb = cast(i32)mp_count_bits(&tmp);
			if (needed_) *needed_ = nb + 1; // signed bit-width, for the diagnostic
			if (nb <= bits-1) {
				return true;
			}
		}
		if (mismatch_) *mismatch_ = AsmMismatch_ImmRange;
		return false;
	}

	case ExactValue_Float:
		// TODO(bill): does any architecture support floating-point immediates?
		// amd64 has no floating-point instruction immediates.
		if (needed_) *needed_ = 0;
		if (mismatch_) *mismatch_ = AsmMismatch_ImmType;
		return false;
	}
	if (mismatch_) *mismatch_ = AsmMismatch_ImmType;
	return false;
}

template <typename AsmCtx>
gb_internal bool asm_register_is_mask(AsmCtx *asm_ctx, String name) {
	return false;
}
gb_internal bool asm_register_is_mask(Asm_amd64 *asm_ctx, String name) {
	auto r = asm_ctx->register_lookup(name);
	return r != Asm_amd64::REG_INVALID && asm_ctx->reg_class(asm_ctx->register_codes[r]) == Asm_amd64::REG_CLASS_K;
}

// Returns true if the operand's Odin type is size/class-compatible with the form's slot.
// On mismatch, fills *mismatch_ for a precise diagnostic. `slot` here is the
// resolved OperandType at the correct (implicit-skipped) slot.
template <typename AsmCtx>
gb_internal bool check_asm_operand_size_class(AsmCtx *asm_ctx, typename AsmCtx::OperandType slot, Operand const *operand,
                                              AsmMismatch *mismatch_, i32 *want_bits_, i32 *got_bits_) {
	if (mismatch_) *mismatch_ = AsmMismatch_None;

	if (determine_asm_operand_kind(operand) == AsmOperand_Symbol) {
		return true; // an address the linker fills in; the slot's kind already took it
	}

	AsmOperandKind slot_kind = asm_ctx->kind_from_operand_type(slot);
	if (slot_kind == AsmOperand_Immediate) {
		i32 want_w = asm_ctx->operand_type_bit_width(slot);   // 32 for OP_IMM32
		if (want_bits_) *want_bits_ = want_w;
		if (operand->mode != Addressing_Constant) {
			return true;   // $-immediate, bound per instantiation; defer
		}
		i32 needed = 0;
		ExactValue ev = operand->value;
		bool ok = check_asm_immediate_value_fits(ev, want_w, &needed, mismatch_);
		if (got_bits_) *got_bits_ = needed;
		return ok;
	}

	// Register / memory-sized slots
	AsmRegClass want_class = asm_ctx->operand_type_reg_class(slot);
	i32         want_w     = asm_ctx->operand_type_bit_width(slot);

	// A slot only a named hardware register can fill (segment/control/debug/x87/MMX)
	// carries no class and, apart from MMX, no width either. Nothing below would
	// reject a template parameter standing in for one.
	u16 want_named = asm_ctx->operand_type_named_reg_class(slot);
	if (want_named != 0) {
		bool ok = false;
		if (operand->expr != nullptr && operand->expr->kind == Ast_AsmRegister) {
			auto r = asm_ctx->register_lookup(operand->expr->AsmRegister.name.string);
			ok = r && asm_ctx->reg_class(asm_ctx->register_codes[r]) == want_named;
		}
		if (!ok) {
			if (mismatch_) *mismatch_ = AsmMismatch_NamedReg;
			return false;
		}
		return true;
	}

	// An opmask register has no Odin type of its own (it is typed as an integer), so it
	// fills an opmask slot whatever its width, and nothing else.
	bool is_mask_reg = operand->expr != nullptr && operand->expr->kind == Ast_AsmRegister &&
	                   asm_register_is_mask(asm_ctx, operand->expr->AsmRegister.name.string);
	if (is_mask_reg) {
		if (want_class == AsmRegClass_Mask) {
			return true;
		}
		if (mismatch_) *mismatch_ = AsmMismatch_Class;
		return false;
	}

	// A pure-label / sizeless slot imposes no reg width/class.
	if (want_class == AsmRegClass_Unknown && want_w == 0) {
		return true;
	}

	bool literal_reg = operand->expr != nullptr && operand->expr->kind == Ast_AsmRegister;
	if (literal_reg && slot_kind == AsmOperand_Register) {
		auto r = asm_ctx->register_lookup(operand->expr->AsmRegister.name.string);
		if (r && asm_hook_literal_register_reject_reason(asm_ctx, slot, r, 0) != nullptr) {
			if (mismatch_) *mismatch_ = AsmMismatch_LiteralReg;
			return false;
		}
	}

	// Determine the type whose width/class we actually measure.
	//
	// Memory operands encode their *access* type as a pointer: `[p]:u8` -> `^u8`,
	// with a bare `rawptr` meaning "unsized" (no explicit `:type` annotation). A
	// register/immediate/parameter operand measures its own type directly.
	Type      *measured   = operand->type;
	bool       is_memory  = (determine_asm_operand_kind(operand) == AsmOperand_Memory);
	if (is_memory) {
		if (are_types_identical(measured, t_rawptr)) {
			// Unsized memory operand: the width is inferred elsewhere (from the
			// register operand or deferred), so nothing to check against here.
			if (want_bits_) *want_bits_ = want_w;
			return true;
		}
		measured = type_deref(measured); // ^u8 -> u8
	}

	AsmRegClass got_class = check_asm_reg_class_from_type(measured);
	i32         got_w     = check_asm_operand_bit_width(measured);
	if (got_w < 0) {
		// Untyped constant: width is a property of the value, not the type.
		if (operand->mode == Addressing_Constant && operand->value.kind == ExactValue_Integer) {
			got_w = cast(i32)mp_count_bits(&operand->value.value_integer);
			if (got_w == 0) {
				got_w = 1; // zero still occupies a slot
			}
		} else {
			got_w = 0; // unknown; skip the width comparison rather than fake a pass
		}
	}
	if (want_bits_) *want_bits_ = want_w;
	if (got_bits_)  *got_bits_  = got_w;

	// Class check (only when the slot constrains a class).
	//
	// A *memory* operand against a register-or-memory slot (e.g. OP_XMM_M64) has no
	// lane semantics -- it is just N bytes of memory -- so its integer/vector class
	// must not be held against the slot's register class. Only width matters for the
	// memory interpretation. Register operands still get the full class check.
	if (want_class != AsmRegClass_Unknown && !is_memory) {
		bool is_lane = asm_ctx->operand_type_is_lane(slot);
		if (!is_lane && !asm_reg_class_compatible(want_class, got_class)) {
			if (mismatch_) *mismatch_ = AsmMismatch_Class;
			return false;
		}
	}

	// Width check.
	if (want_w != 0 && got_w != 0) {
		if (want_class == AsmRegClass_Vector && !is_memory) {
			// A scalar float uses only the low lane, so it may be narrower than the
			// slot; a #simd vector must match the vector width exactly.
			bool is_lane = asm_ctx->operand_type_is_lane(slot);
			bool width_ok = (got_class == AsmRegClass_Float && !is_lane)
			              ? (got_w <= want_w)  // scalar float in a vector slot: narrower ok
			              : (got_w == want_w); // lane element (or #simd vector): exact
			if (!width_ok) {
				if (mismatch_) *mismatch_ = AsmMismatch_Size;
				return false;
			}
		} else if (want_class == AsmRegClass_Float &&
		           got_class  == AsmRegClass_Float && !is_memory &&
		           literal_reg && asm_hook_literal_register_width_agnostic(asm_ctx, 0)) {
			// a float register name carries no width; the slot picks the view
		} else if (want_class == AsmRegClass_Float &&
		           got_class  == AsmRegClass_Float && !is_memory &&
		           !asm_ctx->float_reg_width_is_exact()) {
			// NOTE(bill): architectures such as RISC-V have registers which are
			// always the architecture width
			if (got_w > want_w) {
				if (mismatch_) *mismatch_ = AsmMismatch_Size;
				return false;
			}
		} else if (want_class == AsmRegClass_Integer && !is_memory &&
		           !asm_ctx->integer_reg_width_is_exact()) {
			// NOTE(bill): architectures such as RISC-V have registers which are
			// always the architecture width
			if (literal_reg && asm_hook_literal_register_width_agnostic(asm_ctx, 0)) {
				// a register name carries no width on this register file
			} else if (got_w > want_w) {
				if (mismatch_) *mismatch_ = AsmMismatch_Size;
				return false;
			}
		} else {
			// Integer/mask registers on exact-width targets, and all memory operands.
			if (want_w != got_w) {
				if (mismatch_) *mismatch_ = AsmMismatch_Size;
				return false;
			}
		}
	}
	return true;
}


enum AsmAddrRole {
	AsmAddr_Base,
	AsmAddr_Index,
};

// Validate that a resolved base/index operand is a 32- or 64-bit integer register.
// `reg_name` is the literal register string when the operand was an AstAsmRegister
// (so rsp/esp-as-index can be caught), else the empty string.
gb_internal bool check_asm_addr_register(Operand const *operand, AsmAddrRole role, String reg_name, i32 *width_) {
	char const *role_name = (role == AsmAddr_Base) ? "base" : "index";

	AsmRegClass cls = check_asm_reg_class_from_type(operand->type);
	i32         w   = check_asm_operand_bit_width(operand->type);
	if (width_) *width_ = w;

	if (cls != AsmRegClass_Integer) {
		char const *got = "non-integer";
		if (cls == AsmRegClass_Vector) {
			got = "vector";
		} else if (cls == AsmRegClass_Mask) {
			got = "mask";
		}
		error(operand->expr, "A memory operand's %s must be an integer register, got a %s value", role_name, got);
		return false;
	}
	if (w != 32 && w != 64) {
		error(operand->expr, "A memory operand's %s must be a 32-bit or 64-bit register, got a %d-bit register", role_name, cast(int)w);
		return false;
	}
	if (role == AsmAddr_Index && reg_name.len != 0) {
		if (asm_check_arch() == TargetArch_amd64) {
			// TODO(bill): This is a complete bodge for AMD64, and I need to see if regnalize this further
			// rsp/esp cannot be encoded as an index register.
			if (reg_name == "rsp" || reg_name == "esp") {
				error(operand->expr, "%%%.*s cannot be used as an index register", LIT(reg_name));
				return false;
			}
		}
	}
	return true;
}


gb_internal Type *check_asm_template_signature_params(CheckerContext *ctx, Scope *scope, Ast *_params, bool input_parameters, Array<AsmTemplateEntityDecl> *asm_template_entity_decls) {
	Type *tuple = alloc_type_tuple();
	if (_params == nullptr) {
		return tuple;
	}
	ast_node(field_list, FieldList, _params);
	Slice<Ast *> params = field_list->list;

	Array<Entity *> variables = {};
	variables.allocator = heap_allocator();

	i32 param_index = 0;
	for (Ast *param : params) {
		ast_node(field, Field, param);

		bool prev = ctx->allow_polymorphic_types;
		ctx->allow_polymorphic_types = false;
		Type *type = check_type(ctx, field->type);
		ctx->allow_polymorphic_types = prev;

		if (!is_valid_asm_parameter_type(type)) {
			gbString s = type_to_string(type);
			error(field->type, "Invalid type for an asm template. It must be an integer, float, boolean, pointer, multi-pointer, or #simd vector, got '%s'", s);
			gb_string_free(s);
			continue;
		}

		for_array(j, field->names) {
			Ast *name = field->names[j];

			bool is_poly_name = false;

			switch (name->kind) {
			case Ast_Ident:
				break;
			case Ast_PolyType:
				GB_ASSERT(name->PolyType.specialization == nullptr);
				is_poly_name = true;
				name = name->PolyType.type;
				break;
			}

			if (!ast_node_expect(name, Ast_Ident)) {
				continue;
			}

			if (is_blank_ident(name)) {
				error(name, "All parameters must have a name in an asm template");
				continue;
			}
			Token name_token = name->Ident.token;

			Entity *entity = alloc_entity_param(scope, name_token, type, false, /*is_value*/true);
			if (is_poly_name) {
				entity->flags |= EntityFlag_PolyConst;
				if (is_type_internally_pointer_like(type)) {
					error(name, "Parameters with a pointer-like type cannot be used as $ immediates");
				}
			}

			Entity *found = scope_insert(scope, entity);
			if (found != nullptr) {
				TokenPos pos = found->token.pos;
				error(name_token,
				      "Redeclaration of '%.*s' in this scope\n"
				      "\tat %s",
				      LIT(name_token.string), token_pos_to_string(pos));
				entity = found;
				continue;
			}
			array_add(&variables, entity);

			AsmTemplateEntityDecl ed = asm_template_entity_decl_default(entity);
			if (is_poly_name) {
				ed.kind = AsmTemplateEntityDecl_Immediate;
			}
			if (input_parameters) {
				ed.param_group = AsmTemplateEntityDeclParamGroup_Input;
				ed.param_index = param_index++;
				ed.result_index = -1;
			} else {
				ed.param_group = AsmTemplateEntityDeclParamGroup_Output;
				ed.param_index  = -1;
				ed.result_index = param_index++;
			}

			ed.total_index = cast(i32)asm_template_entity_decls->count;
			array_add(asm_template_entity_decls, ed);
		}
	}

	tuple->Tuple.variables = slice_from_array(variables);

	return tuple;
}

gb_internal AsmTemplateEntityDeclParamGroup check_asm_find_group(Entity *entity, Array<AsmTemplateEntityDecl> const &asm_template_entity_decls, i32 *index_) {
	for_array(i, asm_template_entity_decls) {
		auto const &ed = asm_template_entity_decls[i];
		if (ed.entity == entity) {
			if (index_) *index_ = cast(i32)i;
			return ed.param_group;
		}
	}
	if (index_) *index_ = -1;
	return AsmTemplateEntityDeclParamGroup_Unknown;
};

gb_internal AsmTemplateEntityDeclKind check_asm_find_kind(Entity *entity, Array<AsmTemplateEntityDecl> const &asm_template_entity_decls) {
	for (auto const &ed : asm_template_entity_decls) {
		if (ed.entity == entity) {
			return ed.kind;
		}
	}
	return AsmTemplateEntityDecl_Invalid;
};

gb_internal bool check_asm_is_immediate_param(Entity *tmpl_entity, Operand const *o) {
	Entity *pe = entity_of_node(o->expr);
	if (pe != nullptr && pe->kind == Entity_Variable) {
		return check_asm_find_kind(pe, tmpl_entity->AsmTemplate.decls) == AsmTemplateEntityDecl_Immediate;
	}
	return false;
}

// NOTE(bill): a template opting in to a feature with @(require_target_feature) or @(enable_target_feature)
// must not be rejected because the global build did not enable it
gb_internal bool check_asm_template_feature_is_enabled(Entity *tmpl_entity, String const &feature) {
	if (check_target_feature_is_enabled(feature, nullptr)) {
		return true;
	}
	Type *pt = tmpl_entity->AsmTemplate.proc_type;
	GB_ASSERT(pt->kind == Type_Proc);
	String req = pt->Proc.require_target_feature;
	String en  = pt->Proc.enable_target_feature;

	if (req.len != 0 && check_target_feature_is_superset_of(req, feature, nullptr)) {
		return true;
	}
	if (en.len != 0 && check_target_feature_is_superset_of(en, feature, nullptr)) {
		return true;
	}
	return false;
}


// Does a memory operand's folded constant displacement fit the range the table declares
// for this slot (asm_hook_memory_disp_range)? An operand with no constant displacement,
// a label, or a $-immediate term cannot be checked here and passes.
template <typename AsmCtx>
gb_internal bool check_asm_memory_disp_fits(AsmCtx *asm_ctx, typename AsmCtx::Encoding const &form,
                                            typename AsmCtx::OperandType slot, Operand const *operand,
                                            Array<AsmTemplateEntityDecl> const &decls,
                                            i64 *disp_, i64 *min_, i64 *max_) {
	Ast *e = operand->expr;
	if (e == nullptr || e->kind != Ast_AsmMemoryOperand) {
		return true;
	}
	auto const *m = &e->AsmMemoryOperand;
	if (!m->classify.has_disp_const || m->classify.label != nullptr) {
		return true;
	}
	for (Ast *term : m->terms) {
		if (term == nullptr || term->kind != Ast_AsmMemoryTerm || term->AsmMemoryTerm.scale != nullptr) {
			continue;
		}
		Entity *pe = entity_of_node(term->AsmMemoryTerm.operand);
		if (pe != nullptr && pe->kind == Entity_Variable &&
		    check_asm_find_kind(pe, decls) == AsmTemplateEntityDecl_Immediate) {
			return true; // part of the displacement is a $-immediate, bound per instantiation
		}
	}

	i64 lo = 0;
	i64 hi = 0;
	if (!asm_hook_memory_disp_range(asm_ctx, form, slot, &lo, &hi, 0)) {
		return true;
	}
	i64 disp  = m->classify.disp_total;
	i64 scale = asm_hook_memory_disp_scale(asm_ctx, form, slot, 0);
	if (disp_) *disp_ = disp;
	if (min_)  *min_  = lo;
	if (max_)  *max_  = hi;
	return lo <= disp && disp <= hi && (scale <= 1 || disp % scale == 0);
}

// "a signed 16-bit <noun> (-32768..=32767)", "an unsigned 12-bit <noun> (0..=4095)",
// or "the <noun> range -256..=255" for a range that is not a whole bit-width.
gb_internal gbString asm_describe_range(i64 lo, i64 hi, char const *noun) {
	for (int bits = 1; bits < 63; bits++) {
		i64 half = cast(i64)1 << (bits-1);
		if (lo == -half && hi == half-1) {
			return gb_string_make(heap_allocator(), gb_bprintf("a signed %d-bit %s (%lld..=%lld)", bits, noun, cast(long long)lo, cast(long long)hi));
		}
		if (lo == 0 && hi == (cast(i64)1 << bits)-1) {
			return gb_string_make(heap_allocator(), gb_bprintf("an unsigned %d-bit %s (0..=%lld)", bits, noun, cast(long long)hi));
		}
	}
	return gb_string_make(heap_allocator(), gb_bprintf("the %s range %lld..=%lld", noun, cast(long long)lo, cast(long long)hi));
}

// Checks a constant immediate against the range the table declares for this slot
// (asm_hook_immediate_range). Returns 1 if it fits, 0 if not, and -1 when the table
// declares no range or the operand is not a constant integer, leaving the generic check.
template <typename AsmCtx>
gb_internal int check_asm_immediate_table_range(AsmCtx *asm_ctx, typename AsmCtx::Encoding const &form,
                                                typename AsmCtx::OperandType slot, Operand const *operand,
                                                i64 *min_, i64 *max_) {
	if (operand->mode != Addressing_Constant) {
		return -1;
	}
	ExactValue ev = operand->value;
	if (ev.kind == ExactValue_Float) {
		ev = exact_value_to_integer(ev);
	}
	i64 v = 0;
	if (ev.kind == ExactValue_Bool) {
		v = ev.value_bool ? 1 : 0;
	} else if (ev.kind == ExactValue_Integer) {
		if (mp_count_bits(&ev.value_integer) > 63) {
			v = mp_isneg(&ev.value_integer) ? I64_MIN : I64_MAX; // outside any declarable range
		} else {
			v = exact_value_to_i64(ev);
		}
	} else {
		return -1; // a non-integer: the generic check reports it
	}

	i64 lo = 0;
	i64 hi = 0;
	if (!asm_hook_immediate_range(asm_ctx, form, slot, &lo, &hi, 0)) {
		return -1;
	}
	if (min_) *min_ = lo;
	if (max_) *max_ = hi;
	return (lo <= v && v <= hi) ? 1 : 0;
}

template <typename AsmCtx>
gb_internal void check_asm_specs(AsmCtx *asm_ctx, CheckerContext *ctx, Scope *scope, Slice<Ast *> const &specs, Array<AsmTemplateEntityDecl> *asm_template_entity_decls) {
	StringSet pin_set = {};
	string_set_init(&pin_set, specs.count);
	defer (string_set_destroy(&pin_set));

	StringSet pin_flag_set = {};
	string_set_init(&pin_flag_set, specs.count);
	defer (string_set_destroy(&pin_flag_set));

	for (Ast *spec_ : specs) {
		if (spec_->kind != Ast_AsmSpec) {
			continue;
		}
		ast_node(spec, AsmSpec, spec_);

		GB_ASSERT(spec->name->kind == Ast_Ident);

		Entity *input = scope_lookup_current(scope, spec->name->Ident.interned, spec->name->Ident.hash);
		add_entity_use(ctx, spec->name, input);

		Entity *other_scratch = nullptr;

		String pin = {};
		String pin_flag = {};
		AsmRegClass pin_reg_class = AsmRegClass_Unknown;
		i32         pin_reg_w     = 0;
		if (spec->value != nullptr) {
			if (spec->value->kind == Ast_Ident) {
				other_scratch = scope_lookup_current(scope, spec->value->Ident.interned, spec->value->Ident.hash);
				if (other_scratch) {
					add_entity_use(ctx, spec->value, other_scratch);
					auto group = check_asm_find_group(other_scratch, *asm_template_entity_decls, nullptr);
					if (!group) {
						error(spec->value, "This must be another parameter, got %.*s", LIT(other_scratch->token.string));
					}
				} else {
					error(spec->value, "Undefined parameter declaration '%.*s'", LIT(spec->value->Ident.token.string));
				}
			} else {
				if (spec->value->kind != Ast_AsmRegister) {
					gbString s = expr_to_string(spec->value);
					error(spec->value, "Expected an asm register or scratch parameter, got %s", s);
					gb_string_free(s);
					continue;
				}

				ast_node(reg, AsmRegister, spec->value);
				pin = reg->name.string;
				if (pin.len != 0) {
					Operand op = {};
					if (check_register(asm_ctx, &op, reg)) {
						if (reg->flag.string.len != 0) {
							GB_ASSERT(pin == "flags");
							pin_flag = reg->flag.string;
							if (string_set_update(&pin_flag_set, pin_flag)) {
								error(spec->value, "Pinned register flag %%%.*s.%.*s has already been assigned", LIT(pin), LIT(pin_flag));
							}
						}
						if (string_set_update(&pin_set, pin) && pin != "flags") {
							error(spec->value, "Pinned register %%%.*s has already been assigned", LIT(pin));
						}
						if (reg->flag.string.len == 0) {
							pin_reg_class = check_asm_reg_class_from_type(op.type);
							pin_reg_w     = check_asm_operand_bit_width(op.type);

							char const *why = asm_hook_pin_reject_reason(asm_ctx, asm_ctx->register_lookup(pin), 0);
							if (why != nullptr) {
								error(spec->value, "'asm' parameter '%.*s' cannot be pinned to %%%.*s: %s",
								      LIT(spec->name->Ident.token.string), LIT(pin), why);
								pin_reg_class = AsmRegClass_Unknown; // reported; skip the type comparison
							}
						}
					}
				}
			}
		}

		if (spec->tied_name == nullptr) {
			if (spec->type != nullptr) {
				Type *type = check_type(ctx, spec->type);
				if (!is_valid_asm_parameter_type(type)) {
					gbString s = type_to_string(type);
					error(spec->type, "Invalid type for an asm template. It must be an integer, float, boolean, pointer, multi-pointer, or #simd vector, got '%s'", s);
					gb_string_free(s);
					continue;
				}

				Token name_token = spec->name->Ident.token;

				Entity *entity = alloc_entity_param(scope, name_token, type, false, /*is_value*/true);
				entity->flags |= EntityFlag_Used;

				Entity *found = scope_insert(scope, entity);
				if (found == nullptr) {
					AsmTemplateEntityDecl ed = asm_template_entity_decl_default(entity);
					ed.param_group = AsmTemplateEntityDeclParamGroup_Scratch;
					ed.total_index = cast(i32)asm_template_entity_decls->count;
					ed.pin = pin;
					ed.pin_flag = pin_flag;
					if (pin.len != 0) {
						check_asm_pin_type_compat(pin_reg_class, pin_reg_w, type, spec->value, pin,
						                          spec->name->Ident.token.string);
					}

					if (other_scratch != nullptr) {
						// Width-view of another operand: `p0b: u8 = p0`.
						// p0b shares p0's register, viewed at p0b's declared width.
						GB_ASSERT(spec->value != nullptr);

						i32 src_index = -1;
						auto src_group = check_asm_find_group(other_scratch, *asm_template_entity_decls, &src_index);

						// 1. The source must already exist and be a register-class operand
						//    (you cannot take a width-view of an immediate or memory operand).
						if (src_index < 0) {
							error(spec->value, "'%.*s' must refer to a previously declared parameter", LIT(other_scratch->token.string));
						} else {
							auto &src = (*asm_template_entity_decls)[src_index];

							bool src_is_reg = src_group == AsmTemplateEntityDeclParamGroup_Input  ||
							                  src_group == AsmTemplateEntityDeclParamGroup_Output ||
							                  src_group == AsmTemplateEntityDeclParamGroup_Scratch;
							if (src.kind == AsmTemplateEntityDecl_Immediate || src.kind == AsmTemplateEntityDecl_Memory) {
								src_is_reg = false;
							}
							if (!src_is_reg) {
								error(spec->value, "A width-view can only be taken of a register operand, not '%.*s'", LIT(other_scratch->token.string));
							}

							// 2. The view width must be a legal sub-register width and no wider
							//    than the source (only narrowing views exist).
							i32 view_w = check_asm_operand_bit_width(type);          // this decl's type (u8 -> 8)
							i32 src_w  = check_asm_operand_bit_width(src.entity->type);
							AsmRegClass view_class = check_asm_reg_class_from_type(type);
							AsmRegClass src_class  = check_asm_reg_class_from_type(src.entity->type);

							if (view_class != AsmRegClass_Integer || src_class != AsmRegClass_Integer) {
								error(spec->type, "Width-views are only supported for integer registers");
							} else {
								switch (view_w) {
								case 8: case 16: case 32: case 64:
									if (view_w > src_w) {
										error(spec->type, "A width-view (%d-bit) cannot be wider than its source '%.*s' (%d-bit)",
										      cast(int)view_w, LIT(other_scratch->token.string), cast(int)src_w);
									}
									break;
								default:
									error(spec->type, "A width-view must be an 8, 16, 32, or 64-bit integer type, got a %d-bit type", cast(int)view_w);
									break;
								}
							}

							// 3. A view does not carry its own pin; it inherits the source's register.
							if (pin.len != 0) {
								error(spec->value, "A width-view cannot also be pinned to a register; it inherits the source operand's register");
							}

							ed.kind       = AsmTemplateEntityDecl_Register;
							ed.view_of    = src_index;
							ed.view_bits  = view_w;
							// A view is not itself an input/output/scratch slot for allocation:
							// mark it so the lowering passes skip it. Reuse the Scratch group but
							// with view_of >= 0 as the discriminator (see lowering note).
						}
					}

					if (other_scratch == nullptr && check_asm_reg_class_from_type(type) != AsmRegClass_Unknown) {
						ed.kind = AsmTemplateEntityDecl_Register;
					}

					array_add(asm_template_entity_decls, ed);
				} else {
					TokenPos pos = found->token.pos;
					error(name_token,
					      "Redeclaration of '%.*s' in this scope\n"
					      "\tat %s",
					      LIT(name_token.string), token_pos_to_string(pos));
					entity = found;
					continue;
				}
			} else if (input == nullptr) {
				error(spec->name, "Undefined parameter declaration '%.*s'", LIT(spec->name->Ident.token.string));
				continue;
			} else {
				i32 index = -1;
				auto group = check_asm_find_group(input, *asm_template_entity_decls, &index);
				GB_ASSERT(index >= 0);
				auto *i = &(*asm_template_entity_decls)[index];
				if (i->pin.len == 0) {
					i->pin = pin;
					i->pin_flag = pin_flag;
					if (pin_flag.len != 0 && group != AsmTemplateEntityDeclParamGroup_Output) {
						error(spec->value, "Input parameters cannot be pinned to a flag style register");
					} else if (pin.len != 0 && pin_flag.len == 0) {
						check_asm_pin_type_compat(pin_reg_class, pin_reg_w, input->type, spec->value, pin,
						                          input->token.string);
					}
				} else {
					error(spec_, "Asm register has already been pinned");
				}

				if (other_scratch != nullptr) {
					GB_ASSERT(spec->value != nullptr);
					error(spec->value, "Another parameter must be assigned/paired with a scratch parameter declaration");
				}
			}
		} else {
			GB_ASSERT(spec->tied_name->kind == Ast_Ident);

			if (spec->type != nullptr) {
				error(spec->type, "Tied register definitions cannot have a defined type since the values are already defined");
			}

			if (input == nullptr) {
				error(spec->name, "Undefined parameter declaration '%.*s'", LIT(spec->name->Ident.token.string));
				continue;
			}
			Entity *output = scope_lookup_current(scope, spec->tied_name->Ident.interned, spec->tied_name->Ident.hash);
			if (output == nullptr) {
				error(spec->name, "Undefined parameter declaration '%.*s'", LIT(spec->name->Ident.token.string));
				continue;
			}

			i32 input_index  = -1;
			i32 output_index = -1;

			auto input_group  = check_asm_find_group(input,  *asm_template_entity_decls, &input_index);
			auto output_group = check_asm_find_group(output, *asm_template_entity_decls, &output_index);
			if (input_group != AsmTemplateEntityDeclParamGroup_Input) {
				error(input->token, "Parameter tied with '%.*s' must be an input parameter", LIT(output->token.string));
				continue;
			}
			if (output_group != AsmTemplateEntityDeclParamGroup_Output) {
				error(output->token, "Parameter tied with '%.*s' must be an output parameter", LIT(input->token.string));
				continue;
			}

			GB_ASSERT(input_index >= 0);
			GB_ASSERT(output_index >= 0);

			auto *i = &(*asm_template_entity_decls)[input_index];
			auto *o = &(*asm_template_entity_decls)[output_index];

			i->tie = output_index;
			o->tie = input_index;

			i->pin = pin;
			o->pin = pin;
			if (pin.len != 0) {
				check_asm_pin_type_compat(pin_reg_class, pin_reg_w, input->type,  spec->value, pin, input->token.string);
				check_asm_pin_type_compat(pin_reg_class, pin_reg_w, output->type, spec->value, pin, output->token.string);
			}
			// Tied parameters share one physical register, so they must be the same register family (both integer, or both vector/float).
			// Width may legitimately differ (a narrow read feeding a wide write), so width is intentionally NOT checked.
			{
				AsmRegClass ic = check_asm_reg_class_from_type(input->type);
				AsmRegClass oc = check_asm_reg_class_from_type(output->type);
				bool i_int = (ic == AsmRegClass_Integer);
				bool o_int = (oc == AsmRegClass_Integer);
				bool i_vec = (ic == AsmRegClass_Vector || ic == AsmRegClass_Float);
				bool o_vec = (oc == AsmRegClass_Vector || oc == AsmRegClass_Float);
				if ((i_int && o_vec) || (i_vec && o_int)) {
					error(spec->name, "Tied parameters '%.*s' and '%.*s' share a register but are in different register classes",
					      LIT(input->token.string), LIT(output->token.string));
				}
			}

			if (other_scratch != nullptr) {
				GB_ASSERT(spec->value != nullptr);
				error(spec->value, "Another parameter must be assigned/paired with a scratch parameter declaration, not a tie");
			}

			if (pin_flag.len != 0) {
				error(spec->value, "Input parameters, and thus tied parameters, cannot be pinned to a flag style register");
			}
		}


		for (Ast *dir_ : spec->directives) {
			ast_node(dir, BasicDirective, dir_);
			String name = dir->name.string;
			if (name == "no_init") {
				i32 input_index = -1;
				check_asm_find_group(input, *asm_template_entity_decls, &input_index);
				if (input_index >= 0) {
					auto *i = &(*asm_template_entity_decls)[input_index];
					i->no_init = true;
					if (i->tie >= 0) {
						auto *o = &(*asm_template_entity_decls)[i->tie];
						o->no_init = true;
					}
				}
			} else {
				error(dir_, "Invalid directive for an asm specification, got '#%.*s'", LIT(name));
			}
		}
	}
}

template <typename AsmCtx>
gb_internal bool check_register(AsmCtx *asm_ctx, Operand *operand, AstAsmRegister *asm_reg) {
	String name = asm_reg->name.string;
	if (asm_reg->flag.kind == Token_Ident && name != "flags" &&
	    asm_hook_register_accepts_flag(asm_ctx, asm_ctx->register_lookup(name), asm_reg->flag.string, 0)) {
		// a table-defined accessor (an RSP vector element); the slot checks it once a form matches
	} else if (asm_reg->flag.kind == Token_Ident) {
		bool ok = true;
		i32 width = 0;

		String flag = asm_reg->flag.string;
		if (name != "flags") {
			error(asm_reg->name, "Register flags can only be called on %%flags");
			ok = false;
		} else {
			i32 bit = asm_ctx->flag_bit_from_name(flag, &width);
			if (bit < 0) {
				error(asm_reg->flag, "Unknown register %%flags name: %.*s", LIT(flag));
				ok = false;
			}
		}

		operand->type = t_bool;
		if (width > 1) {
			operand->type = t_u8;
		}
		return ok;
	}

	auto r = asm_ctx->register_lookup(name);
	if (r) {
		if (char const *reason = asm_hook_literal_register_reject_reason_in_body(asm_ctx, r, asm_check_noreorder_body, 0)) {
			error(asm_reg->name, "Register %%%.*s %s", LIT(name), reason);
			return false;
		}
		operand->mode = Addressing_Value;

		u16 width_in_bits = asm_ctx->reg_size(r);
		switch (width_in_bits) {
		case 0:
			// a register whose class the width table cannot describe, `%rip` being the only one.
			// anchored on the name rather than the operand, which clobbers and pins do not have
			error(asm_reg->name, "Asm registers with no operand width are not supported: %%%.*s", LIT(name));
			return false;
		case 8:
			operand->type = t_u8;
			break;
		case 16:
			operand->type = t_u16;
			break;
		case 32:
			operand->type = asm_hook_register_is_float(asm_ctx, r, 0) ? t_f32 : t_u32;
			break;
		case 64:
			operand->type = asm_hook_register_is_float(asm_ctx, r, 0) ? t_f64 : t_u64;
			break;
		case 80:
			error(asm_reg->name, "80-bit width asm registers are not supported");
			return false;
		case 128:
			operand->type = alloc_type_simd_vector(4, t_f32);
			break;
		case 256:
			operand->type = alloc_type_simd_vector(8, t_f32);
			break;
		case 512:
			operand->type = alloc_type_simd_vector(16, t_f32);
			break;
		default:
			error(asm_reg->name, "%d-bit width asm registers are not supported", width_in_bits);
			return false;
		}

		return true;
	}

	if (char const *reason = asm_hook_register_unavailable_reason(asm_ctx, name, 0)) {
		error(asm_reg->name, "Register %%%.*s %s", LIT(name), reason);
		return false;
	}

	ERROR_BLOCK();
	error(asm_reg->name, "Unknown register for this target platform: %%%.*s", LIT(name));
	{
		auto dym = did_you_mean_make(heap_allocator(), asm_ctx->register_map.count, name);
		defer (did_you_mean_destroy(&dym));
		for (auto const &entry : asm_ctx->register_map) {
			did_you_mean_append(&dym, entry.key);
		}
		check_did_you_mean_print(&dym, "%");
	}
	return false;
}

enum CheckMnemomicResult {
	CheckMnemomic_Invalid,
	CheckMnemomic_Mnemonic,
	CheckMnemomic_PseudoMnemonic,
	CheckMnemomic_PseudoMacroMnemonic,
	CheckMnemomic_Prefix,
};

template <typename AsmCtx>
gb_internal bool check_pseudo_macro_mnemonic(AsmCtx *asm_ctx, Entity *tmpl_entity,
                                             AstAsmInstruction *instr, Slice<Operand> const &operands) {
	if (asm_check_arch() != TargetArch_riscv64) {
		return false;
	}

	/*
		NOTE(bill): this is probably not even a complete list when it comes to
		of the pseudo macro mnemonics, but this currently covers most of them.
		It just handles those edge cases directly as the LLVM assembler will
		handle them directly any way.
	*/

	int const XLEN = cast(int)asm_check_pointer_bits();

	String name = instr->name->Ident.token.string;

	auto want_int_reg = [&](Operand const *o, char const *role) {
		if (determine_asm_operand_kind(o) != AsmOperand_Register ||
		    check_asm_reg_class_from_type(o->type) != AsmRegClass_Integer) {
			error(o->expr, "'%.*s' %s must be an integer register", LIT(name), role);
			return false;
		}
		int width = check_asm_operand_bit_width(o->type);
		if (width > XLEN) {
			error(o->expr, "'%.*s' %s is wider than the %d-bit register width, got %d-bits", LIT(name), role, XLEN, width);
			return false;
		}
		return true;
	};

	if (name == "li") { // li rd, imm  — dest reg + assemble-time integer that fits XLEN (or a $-immediate)
		if (operands.count != 2) {
			error(instr->name, "'%.*s' expects 2 operands, got %td", LIT(name), operands.count);
			return true; // it exists but incorrectly handled
		}
		want_int_reg(&operands[0], "destination");
		Operand const *imm = &operands[1];
		if (imm->mode == Addressing_Constant) {
			ExactValue ev = exact_value_to_integer(imm->value);
			if (ev.kind != ExactValue_Integer) {
				error(imm->expr, "'%.*s' immediate must be an integer constant", LIT(name));
				return true;
			}
			AsmMismatch m = AsmMismatch_None; i32 needed = 0;
			if (!check_asm_immediate_value_fits(ev, XLEN, &needed, &m)) {
				gbString vs = exact_value_to_string(ev);
				error(imm->expr, "'%.*s' immediate %s does not fit in a %d-bit register (needs %d bits)", LIT(name), vs, XLEN, needed);
				gb_string_free(vs);
			}
		} else if (!check_asm_is_immediate_param(tmpl_entity, imm)) {
			error(imm->expr, "'li' source must be a constant integer or a $ immediate parameter");
		}
		return true;
	} else if (name == "la" || name == "lla") { // la / lla rd, symbol  — dest reg + a label (or symbol, once representable)
		if (operands.count != 2) {
			error(instr->name, "'%.*s' expects 2 operands, got %td", LIT(name), operands.count);
			// NOTE(bill): it exists but incorrectly handled
			return true;
		}
		want_int_reg(&operands[0], "destination");
		if (determine_asm_operand_kind(&operands[1]) != AsmOperand_Label) {
			error(operands[1].expr, "'%.*s' source must be a label", LIT(name));
		}
		return true;
	}

	return false;
}

template <typename AsmCtx>
gb_internal CheckMnemomicResult check_mnemonic_name(AsmCtx *asm_ctx, AstAsmInstruction *instr, u16 *mnemonic_, u8 *suffix_flags_) {
	Token token = instr->name->Ident.token;
	GB_ASSERT_MSG(token.kind == Token_Ident || token_is_keyword(token.kind), "got %.*s of kind %.*s", LIT(token.string), LIT(token_strings[token.kind]));
	String name = token.string;
	auto p = asm_ctx->prefix_lookup(name);
	if (p) {
		if (mnemonic_) *mnemonic_ = cast(u16)p;
		return CheckMnemomic_Prefix;
	}
	auto m = asm_ctx->mnemonic_lookup(name);
	if (m) {
		if (mnemonic_) *mnemonic_ = cast(u16)m;
		return CheckMnemomic_Mnemonic;
	}
	auto pm = asm_ctx->pseudo_mnemonic_lookup(name);
	if (pm) {
		if (mnemonic_) *mnemonic_ = pm;
		return CheckMnemomic_PseudoMnemonic;
	}

	u8 suffix_flags = 0;
	auto om = asm_ctx->mnemonic_lookup_ordered(name, &suffix_flags);
	if (om) {
		if (mnemonic_)     *mnemonic_     = cast(u16)om;
		if (suffix_flags_) *suffix_flags_ = suffix_flags;
		return CheckMnemomic_Mnemonic;
	}

	auto pmm = asm_ctx->pseudo_macro_mnemonic_lookup(name);
	if (pmm) {
		if (mnemonic_) *mnemonic_ = cast(u16)pmm;
		return CheckMnemomic_PseudoMacroMnemonic;
	}

	ERROR_BLOCK();
	if (char const *why = asm_hook_mnemonic_unavailable_reason(asm_ctx, name, 0)) {
		error(instr->name, "'%.*s' %s", LIT(name), why);
		return CheckMnemomic_Invalid;
	}
	if (instr->operands.count == 0) {
		error(instr->name, "Unknown mnemonic/prefix for this target platform: %.*s", LIT(name));
	} else {
		error(instr->name, "Unknown mnemonic for this target platform: %.*s", LIT(name));

	}
	auto dym = did_you_mean_make(heap_allocator(), asm_ctx->MNEMONIC_COUNT, name);
	defer (did_you_mean_destroy(&dym));
	for (u16 i = asm_ctx->M_INVALID+1; i < asm_ctx->MNEMONIC_COUNT; i++) {
		String str = asm_ctx->mnemonic_strings[i];
		did_you_mean_append(&dym, str);
	}
	if (instr->operands.count == 0) {
		for (u16 i = asm_ctx->PREFIX_INVALID+1; i < asm_ctx->PREFIX_COUNT; i++) {
			String str = asm_ctx->prefix_strings[i];
			did_you_mean_append(&dym, str);
		}
	}
	check_did_you_mean_print(&dym);
	return CheckMnemomic_Invalid;
}

// An operand whose own check already failed and reported (an unknown register, an
// undeclared name). Matching it against forms would only add errors about a value
// that does not exist, such as "got 0-bit unknown register".
gb_internal bool check_asm_operand_failed(Operand const &o) {
	if (o.expr == nullptr || o.type != t_invalid) {
		return false;
	}
	return o.expr->kind == Ast_AsmRegister || o.expr->kind == Ast_Ident;
}

gb_internal bool check_asm_instr_targets_internal_label(AstAsmInstruction *instr) {
	bool saw_label = false;
	for (Ast *op : instr->operands) {
		if (op->kind == Ast_AsmLabelDecl) {
			saw_label = true; // resolved against label_scope during operand checking
		}
	}
	return saw_label;
}


template <typename AsmCtx>
gb_internal void check_operand_constraints(AsmCtx *asm_ctx, Slice<Operand> const &operands, u16 mnemonic, String const &name) {
	i32 word_bits = asm_check_pointer_bits();

	// Value-range constraints (shift-count in range, non-zero divisor). Every mnemonic
	// decision lives in asm_ctx->operand_value_constraint; the logic below names none.
	for_array(i, operands) {
		Operand const *op = &operands[i];
		if (op->mode != Addressing_Constant) {
			continue; // register count (cl/rs2) or $-immediate: not knowable here
		}
		ExactValue ev = exact_value_to_integer(op->value);
		if (ev.kind != ExactValue_Integer) {
			continue;
		}

		AsmOperandConstraint c = asm_ctx->operand_value_constraint(mnemonic, cast(int)i);
		switch (c.kind) {
		case AsmOperandConstraint_ShiftCount: {
			i32 width = 0;
			if (c.width_operand < 0) {
				width = word_bits;
			} else if (c.width_operand < operands.count) {
				width = check_asm_operand_bit_width(operands[c.width_operand].type);
			}
			if (width <= 0) {
				break; // unknown target width; nothing to compare against
			}
			mp_int const *v = &ev.value_integer;
			bool too_big = mp_count_bits(v) > 63;
			i64  count   = too_big ? 0 : exact_value_to_i64(ev);
			if (mp_isneg(v) || too_big || count >= width) {
				gbString vs = exact_value_to_string(ev);
				error(op->expr, "'%.*s' shift count %s is out of range for the %d-bit operand (must be 0..<%d)",
				      LIT(name), vs, cast(int)width, cast(int)width);
				gb_string_free(vs);
			}
		} break;

		case AsmOperandConstraint_NonZeroDivisor:
			if (mp_iszero(&ev.value_integer)) {
				error(op->expr, "'%.*s' divides by a constant zero", LIT(name));
			}
			break;

		case AsmOperandConstraint_None:
			break;
		}

		if (mp_count_bits(&ev.value_integer) <= 63) {
			char const *reason = asm_hook_operand_value_reject_reason(asm_ctx, mnemonic, cast(int)i, exact_value_to_i64(ev), 0);
			if (reason != nullptr) {
				gbString vs = exact_value_to_string(ev);
				error(op->expr, "'%.*s' operand-%td immediate %s %s", LIT(name), i, vs, reason);
				gb_string_free(vs);
			}
		}
	}
}

// The parameter pinned to the same register as the literal %`reg_name`, or -1. Only
// registers outside the table's tracked clobber set are matched here, by register_codes:
// a tracked register already reaches its pin through the clobber bit. Tied parameters
// share a pin, so `prefer` picks the input (for a read) or the output (for a write).
template <typename AsmCtx>
gb_internal i32 asm_decl_index_pinned_to_untracked_reg(AsmCtx *asm_ctx, Array<AsmTemplateEntityDecl> const &decls,
                                                       String const &reg_name, AsmTemplateEntityDeclParamGroup prefer) {
	if (asm_ctx->clobber_bit_for_reg_name(reg_name) != 0) {
		return -1;
	}
	auto r = asm_ctx->register_lookup(reg_name);
	if (!r) {
		return -1;
	}
	AsmTableRegCode<AsmCtx> code = asm_register_code(asm_ctx, r);
	i32 found = -1;
	for_array(i, decls) {
		auto const &ed = decls[i];
		if (ed.pin.len == 0 || ed.pin_flag.len != 0 || ed.entity == nullptr) {
			continue;
		}
		auto pr = asm_ctx->register_lookup(ed.pin);
		if (!pr || asm_register_code(asm_ctx, pr) != code) {
			continue;
		}
		if (ed.param_group == prefer) {
			return cast(i32)i;
		}
		if (found < 0) {
			found = cast(i32)i;
		}
	}
	return found;
}

// An instruction writes the parameter decls[di] by name. The compiler gives an input
// parameter no output constraint and no clobber, so it assumes the register still holds
// the argument afterwards and may keep using it. Only a tied input ([a -> r]) has a
// register the template may overwrite, so a write to any other input, or to a width-view
// of one, is an error. Outputs and scratch registers are the template's to write.
gb_internal void check_asm_input_parameter_write(AsmCfg *cfg, Array<AsmTemplateEntityDecl> const &decls,
                                                 String const &mnemonic, i32 di, Ast *node) {
	if (di < 0 || di >= decls.count) {
		return;
	}
	i32 si = decls[di].view_of >= 0 ? decls[di].view_of : di;
	if (si < 0 || si >= decls.count) {
		return;
	}
	auto const &input = decls[si];
	if (input.param_group != AsmTemplateEntityDeclParamGroup_Input || input.tie >= 0 ||
	    input.kind == AsmTemplateEntityDecl_Immediate || input.entity == nullptr) {
		return;
	}
	for (Entity *e : cfg->reported_input_writes) {
		if (e == input.entity) {
			return;
		}
	}
	array_add(&cfg->reported_input_writes, input.entity);

	String input_name  = input.entity->token.string;
	String output_name = {};
	for (auto const &ed : decls) {
		if (ed.param_group == AsmTemplateEntityDeclParamGroup_Output && ed.tie < 0 &&
		    ed.pin_flag.len == 0 && ed.entity != nullptr) {
			output_name = ed.entity->token.string;
			break;
		}
	}

	gbString what = gb_string_make(heap_allocator(), "");
	if (si != di) {
		String view_name = decls[di].entity != nullptr ? decls[di].entity->token.string : str_lit("?");
		what = gb_string_append_fmt(what, "'%.*s', a view of the input parameter '%.*s'", LIT(view_name), LIT(input_name));
	} else {
		what = gb_string_append_fmt(what, "the input parameter '%.*s'", LIT(input_name));
	}
	if (output_name.len != 0) {
		error(node, "'%.*s' writes %s; the compiler assumes an input keeps its value. "
		            "Tie it to an output ('%.*s -> %.*s') or copy it to a scratch register first",
		      LIT(mnemonic), what, LIT(input_name), LIT(output_name));
	} else {
		error(node, "'%.*s' writes %s; the compiler assumes an input keeps its value. "
		            "Tie it to an output ('%.*s -> <output>') or copy it to a scratch register first",
		      LIT(mnemonic), what, LIT(input_name));
	}
	gb_string_free(what);
}

// An instruction writes the literal register in `reg_expr`. A register in the table's
// tracked clobber set is clobbered implicitly, which tells the compiler about the write.
// Any other register is not, so writing one that holds an untied input is an error on
// every target, as writing the input by name is (check_asm_input_parameter_write). When
// the table asks for it (asm_hook_register_write_needs_clobber), every write must be one
// the compiler is told about: the register is pinned to an output, a scratch, or a tied
// input, or it is declared with #clobber/#preserve. Otherwise the compiler may keep a live
// value there across the template.
template <typename AsmCtx>
gb_internal void check_asm_literal_register_write(AsmCtx *asm_ctx, AsmCfg *cfg, Array<AsmTemplateEntityDecl> const &decls,
                                                  String const &mnemonic, Ast *reg_expr) {
	String reg_name = reg_expr->AsmRegister.name.string;
	auto r = asm_ctx->register_lookup(reg_name);
	if (!r) {
		return;
	}
	bool needs_clobber = asm_hook_register_write_needs_clobber(asm_ctx, r, 0);
	if (!needs_clobber && asm_ctx->clobber_bit_for_reg_name(reg_name) != 0) {
		return; // clobbered implicitly
	}
	AsmTableRegCode<AsmCtx> code = asm_register_code(asm_ctx, r);
	for (AsmRegCode c : cfg->declared_write_reg_codes) {
		if (c == code) {
			return;
		}
	}
	for (AsmRegCode c : cfg->reported_write_reg_codes) {
		if (c == code) {
			return;
		}
	}

	for (auto const &ed : decls) {
		if (ed.pin.len == 0 || ed.pin_flag.len != 0 || ed.entity == nullptr) {
			continue;
		}
		auto pr = asm_ctx->register_lookup(ed.pin);
		if (!pr || asm_register_code(asm_ctx, pr) != code) {
			continue;
		}
		if (ed.param_group == AsmTemplateEntityDeclParamGroup_Input && ed.tie < 0 &&
		    !asm_hook_input_parameters_are_writable(asm_ctx, 0)) {
			array_add(&cfg->reported_write_reg_codes, cast(AsmRegCode)code);
			error(reg_expr, "'%.*s' writes %%%.*s, which holds the input '%.*s'; the compiler assumes an input keeps its value, "
			                "so tie '%.*s' to an output or copy it into a scratch register before writing",
			      LIT(mnemonic), LIT(reg_name), LIT(ed.entity->token.string), LIT(ed.entity->token.string));
		}
		return; // an output, scratch, or tied input: the constraints already cover the write
	}

	if (!needs_clobber) {
		return;
	}
	array_add(&cfg->reported_write_reg_codes, cast(AsmRegCode)code);
	error(reg_expr, "'%.*s' writes %%%.*s, which is not pinned to an output or scratch parameter; "
	                "add '#clobber %%%.*s' so the compiler does not keep a live value in it",
	      LIT(mnemonic), LIT(reg_name), LIT(reg_name));
}

template <typename AsmCtx>
gb_internal bool check_mnemonic(AsmCtx *asm_ctx, CheckerContext *ctx, Entity *tmpl_entity, AstAsmInstruction *instr,
                                u16 mnemonic, u16 pseudo_mnemonic, Slice<Operand> const &operands,
                                u8 previous_prefix, Ast *previous_prefix_instr,
                                AsmCfg *cfg) {
	GB_ASSERT(mnemonic > 0);
	auto   forms         = asm_ctx->encoding_forms(mnemonic);
	auto   clobber_forms = asm_ctx->clobber_forms(mnemonic);
	String name          = asm_ctx->mnemonic_strings[mnemonic];

	auto alias = asm_ctx->pseudo_alias(cast(u16)pseudo_mnemonic);
	if (pseudo_mnemonic) {
		name = asm_ctx->pseudo_mnemonic_strings[pseudo_mnemonic];
	}

	AsmInstructionFacts *facts = gb_alloc_item(permanent_allocator(), AsmInstructionFacts);
	facts->node = instr;
	facts->name = name;
	facts->gen_params.allocator  = heap_allocator();
	facts->read_params.allocator = heap_allocator();

	defer ({
		for (auto const &op : operands) {
			if (op.expr->kind != Ast_AsmLabelDecl) {
				continue;
			}
			Entity *e = op.expr->AsmLabelDecl.name->Ident.entity;
			if (e == nullptr || e->kind != Entity_Label) {
				continue;
			}
			facts->branch_target = e;
			break;
		}

		instr->facts = facts;
	});


	bool is_pseudo             = pseudo_mnemonic != 0;
	int  target_explicit_count = is_pseudo ? alias.nargs : -1;

	auto form_user_operand_count = [&](typename AsmCtx::Encoding const &form) -> int {
		int count = is_pseudo ? target_explicit_count : cast(int)form.explicit_count();
		GB_ASSERT_MSG(count <= 4, "%d", count);
		return gb_max(count, 0);
	};

	auto pseudo_alias_arg_operand_index = [](AsmCtx *asm_ctx, auto a, int arg_index) -> int {
		if (arg_index < 0 || arg_index > 2) {
			return -1;
		}
		auto want = cast(typename AsmCtx::AliasSrc)(asm_ctx->AliasSrc_ARG0 + arg_index);
		for (int i = 0; i < gb_count_of(a.src); i++) {
			if (a.src[i] == want) {
				return i;
			}
		}
		return -1;
	};

	auto user_operand_target_index = [&](int user_i) -> int {
		if (!is_pseudo) {
			return user_i;
		}
		return pseudo_alias_arg_operand_index(asm_ctx, alias, user_i);
	};

	auto operand_slot_type = [&](typename AsmCtx::Encoding const &form, int user_index) -> typename AsmCtx::OperandType {
		int raw_slot = -1;
		if (is_pseudo) {
			raw_slot = user_operand_target_index(user_index);
		} else {
			raw_slot = asm_ctx->form_explicit_slot(form, user_index);
		}
		if (0 <= raw_slot && raw_slot < cast(int)gb_count_of(form.ops)) {
			return form.ops[raw_slot];
		}
		return asm_ctx->OP_NONE;
	};

	auto describe_form = [&](typename AsmCtx::Encoding const &form, typename AsmCtx::Clobber const &clobber, isize max_count) -> gbString {
		gbString s = gb_string_make(heap_allocator(), "");
		int count = form_user_operand_count(form);
		for (int i = 0; i < count; i++) {
			auto slot = operand_slot_type(form, i);
			AsmOperandKind k = asm_ctx->kind_from_operand_type(slot);
			AsmRegClass    c = asm_ctx->operand_type_reg_class(slot);
			i32            w = asm_ctx->operand_type_bit_width(slot);

			if (k == AsmOperand_Label || k == AsmOperand_JumpTarget) {
				s = gb_string_appendc(s, "label");
			} else if (k == AsmOperand_Immediate) {
				s = (w > 0) ? gb_string_append_fmt(s, "imm%d", cast(int)w)
				            : gb_string_appendc(s, "imm");
			} else {
				char const *reg = "reg";
				switch (c) {
				case AsmRegClass_Integer: reg = "r";   break;
				case AsmRegClass_Float:   reg = "f";   break;
				case AsmRegClass_Vector:  reg = "v";   break;
				case AsmRegClass_Mask:    reg = "k";   break;
				default:                  reg = "reg"; break;
				}
				switch (k) {
				case AsmOperand_Register:
					s = (w > 0) ? gb_string_append_fmt(s, "%s%d", reg, cast(int)w)
					            : gb_string_appendc(s, reg);
					break;
				case AsmOperand_Lane:
					s = (w > 0) ? gb_string_append_fmt(s, "v%d[i]", cast(int)w)
					            : gb_string_appendc(s, "v[i]");
					break;
				case AsmOperand_Memory:
					s = (w > 0) ? gb_string_append_fmt(s, "m%d", cast(int)w)
					            : gb_string_appendc(s, "m");
					break;
				case AsmOperand_Register_Or_Memory:
					s = (w > 0) ? gb_string_append_fmt(s, "%s/m%d", reg, cast(int)w)
					            : gb_string_append_fmt(s, "%s/m", reg);
					break;
				case AsmOperand_RegisterShift:
					s = (w > 0) ? gb_string_append_fmt(s, "%s%d{,sh}", reg, cast(int)w)
					            : gb_string_append_fmt(s, "%s{,sh}", reg);
				default:
					s = gb_string_appendc(s, "operand");
					break;
				}
			}

			if (i+1 < count) {
				s = gb_string_appendc(s, ", ");
			}

			if (max_count > 1) {
				switch (k) {
				case AsmOperand_Label: // 5 characters
				case AsmOperand_JumpTarget:
					break;
				case AsmOperand_Immediate: // 3+ characters
				case AsmOperand_Register_Or_Memory:
					if (w == 0) {
						s = gb_string_appendc(s, "   ");
					} else if (w < 10) {
						s = gb_string_appendc(s, "  ");
					} else if (w < 100) {
						s = gb_string_appendc(s, " ");
					}
					break;
				case AsmOperand_Register: // 1+ characters
				case AsmOperand_Lane:
				case AsmOperand_Memory:
					if (w == 0) {
						s = gb_string_appendc(s, "    ");
					} else if (w < 10) {
						s = gb_string_appendc(s, "   ");
					} else if (w < 100) {
						s = gb_string_appendc(s, "  ");
					} else {
						s = gb_string_appendc(s, " ");
					}
					break;
				case AsmOperand_RegisterShift:
					// "<reg><w>{,sh}" — 5 trailing chars beyond the register arm
					if      (w == 0)   s = gb_string_appendc(s, " ");
					else if (w < 10)   s = gb_string_appendc(s, "");
					// tune to match your actual column width; the point is: don't leave it unpadded
					break;
				}
			}
		}
		bool all_implicit = true;
		for (int i = 0; i < count; i++) {
			auto slot = operand_slot_type(form, i);
			AsmOperandKind k = asm_ctx->kind_from_operand_type(slot);
			switch (k) {
			case AsmOperand_Label:
			case AsmOperand_JumpTarget:
			case AsmOperand_Register:
			case AsmOperand_RegisterShift:
			case AsmOperand_Lane:
			case AsmOperand_Memory:
			case AsmOperand_Register_Or_Memory:
				all_implicit = false;
				break;
			case AsmOperand_Immediate:
				break;
			}

			if (!all_implicit) {
				break;
			}
		}
		if (all_implicit) {
			auto print_set = [&](char const *name, u16 bits) {
				if (bits == 0) {
					return;
				}
				int count = 0;
				s = gb_string_appendc(s, " ");
				s = gb_string_appendc(s, name);
				s = gb_string_appendc(s, "={");
				for (u16 bit = 1; bit != 0; bit <<= 1) {
					if ((bits & bit) == 0) {
						continue;
					}
					char const *rname = asm_ctx->clobber_reg_bit_name(bit);
					if (count++ > 0) {
						s = gb_string_appendc(s, ", ");
					}
					s = gb_string_appendc(s, rname);
				}
				s = gb_string_appendc(s, "}");
			};

			u16 implicit_wr = clobber.implicit_wr & asm_ctx->CLOBBER_REGS_NAMED;
			u16 implicit_rd = clobber.implicit_rd & asm_ctx->CLOBBER_REGS_NAMED;

			u16 implicit_rw = implicit_wr | implicit_rd;

			if (implicit_rw != 0) {
				s = gb_string_appendc(s, "         //");
			}

			implicit_wr &= ~implicit_rw;
			implicit_rd &= ~implicit_rw;

			print_set("read/writes", implicit_rw);
			print_set("writes",      implicit_wr);
			print_set("reads",       implicit_rd);
		}


		return s;
	};

	auto print_closest_form = [&](isize form_index) {
		if (form_index < 0) {
			return;
		}

		gbString desc = describe_form(forms[form_index], clobber_forms[form_index], 1);
		defer (gb_string_free(desc));
		String line = make_string(cast(u8 const *)desc, gb_string_length(desc));
		line = string_trim_trailing_whitespace(line);
		if (line.len == 0) {
			error_line("\tClosest form: '%.*s'\n", LIT(name));
		} else {
			error_line("\tClosest form: '%.*s %.*s'\n", LIT(name), LIT(line));
		}
	};

	auto print_possible_forms = [&]() {
		Array<gbString> lines = {};
		lines.allocator = heap_allocator();
		defer (array_free(&lines));
		defer (
			for_array(i, lines) {
				gb_string_free(lines[i]);
			}
		);

		for_array(fi, forms) {
			gbString desc = describe_form(forms[fi], clobber_forms[fi], forms.count);
			bool dup = false;
			for (auto const &l : lines) {
				if (gb_string_are_equal(l, desc)) {
					dup = true;
					break;
				}
			}
			if (dup) {
				gb_string_free(desc);
			} else {
				array_add(&lines, desc);
			}
		}
		if (lines.count == 0) {
			return;
		}

		error_line("\tPossible forms for '%.*s':\n", LIT(name));
		error_line("\t\t(r: int, v: vector, f: float, k: mask, m: memory,\n");
		error_line("\t\t r/m: reg-or-mem, imm: immediate; number: bit=width)\n");

		isize const MAX_SHOWN = 32;
		isize shown = gb_min(lines.count, MAX_SHOWN);
		for (isize i = 0; i < shown; i++) {
			String line = make_string(cast(u8 const *)lines[i], gb_string_length(lines[i]));
			if (line.len == 0) {
				error_line("\t\t%.*s\n", LIT(name)); // zero-operand form
			} else {
				error_line("\t\t%.*s %.*s\n", LIT(name), LIT(line));
			}
		}
		if (lines.count > shown) {
			isize rest = lines.count - shown;
			error_line("\t\t... and %td more form%s\n", rest, rest == 1 ? "" : "s");
		}
	};

	int min_count = I32_MAX;
	int max_count = -1;

	for (auto form : forms) {
		int explicit_count = cast(int)form.explicit_count();
		min_count = gb_min(min_count, explicit_count);
		max_count = gb_max(max_count, explicit_count);
	}
	min_count = gb_max(min_count, 0);
	max_count = gb_max(max_count, 0);

	if (is_pseudo) {
		min_count = gb_min(min_count, target_explicit_count);
		max_count = gb_min(max_count, target_explicit_count);
	}

	// A prefix that none of this mnemonic's forms can take is unconditionally wrong,
	// independent of whether the operands match — catch it even on a match failure.
	if (previous_prefix > 0) {
		bool any_form_accepts = false;
		for (auto &form : forms) {
			bool req_mem = false;
			if (asm_ctx->prefix_kind_okay(previous_prefix, form, &req_mem)) {
				any_form_accepts = true;
				break;
			}
		}
		if (!any_form_accepts) {
			error(previous_prefix_instr ? previous_prefix_instr : instr->name,
			      "Asm prefix cannot be applied to '%.*s'", LIT(name));
		}
	}

	auto valid_spots = slice_make<bool>(heap_allocator(), max_count);
	defer (slice_free(&valid_spots, heap_allocator()));

	auto possible_kinds = slice_make<AsmOperandKind>(heap_allocator(), max_count);
	defer (slice_free(&possible_kinds, heap_allocator()));

	auto possible_class_kinds = slice_make<AsmRegClass>(heap_allocator(), max_count);
	defer (slice_free(&possible_class_kinds, heap_allocator()));

	bool  matched          = false;
	isize valid_form_index = -1;

	// Some instructions have no explicit operands but encode an implicit register
	// (exp. in/out use AL, AX, or EAX with DX). The template exposes this
	// register as a pinned parameter, whose width determines the encoding.
	//
	// Without this check, all zero-operand forms score equally, and the first
	// matching table entry wins.
	auto implicit_operands_match_pins = [&](typename AsmCtx::Encoding const &form) {
		GB_ASSERT(tmpl_entity->kind == Entity_AsmTemplate);
		auto const &decls = tmpl_entity->AsmTemplate.decls;

		for (auto slot : form.ops) {
			if (slot == asm_ctx->OP_NONE || !asm_ctx->operand_type_is_implicit(slot)) {
				continue;
			}

			u16 implicit_bit = asm_ctx->clobber_bit_for_reg_name(asm_ctx->implicit_reg_name(slot));
			i32 implicit_width = asm_ctx->operand_type_bit_width(slot);
			if (implicit_bit == 0 || implicit_width == 0) {
				continue;
			}

			for (auto const &decl : decls) {
				if (decl.pin.len == 0 || asm_ctx->clobber_bit_for_reg_name(decl.pin) != implicit_bit) {
					continue;
				}
				// A pin names a physical register family: %eax and %al share
				// RAX clobber bit -> its type supplies the sub-register width
				if (decl.entity != nullptr && check_asm_operand_bit_width(decl.entity->type) != implicit_width) {
					return false;
				}
			}
		}
		return true;
	};

	isize best_form  = -1;
	int   best_score = -1;
	int   best_dist  = I32_MAX; // secondary: prefer smaller width distance
	int   best_pref  = -1;      // tertiary: prefer wider slots (r64 over r32)

	for_array(form_index, forms) {
		auto &form = forms[form_index];

		if (is_pseudo) {
			// A pseudo-instruction takes its alias's argument count and fills the target
			// form's other slots itself (riscv64 `mv rd, rs` is `addi rd, rs, 0`), so the
			// user's operands are counted against the alias, not the target form.
			if (cast(int)form.explicit_count() < target_explicit_count ||
			    operands.count != target_explicit_count) {
				continue;
			}
		} else if (operands.count != cast(int)form.explicit_count()) {
			continue;
		}
		if (!implicit_operands_match_pins(form)) {
			continue;
		}

		int score      = 0;
		int width_dist = 0;
		int width_pref = 0;

		for_array(i, operands) {
			auto type = operand_slot_type(form, cast(int)i);
			Operand const *operand = &operands[i];
			AsmOperandKind dst = asm_ctx->kind_from_operand_type(type);
			AsmOperandKind src = determine_asm_operand_kind(operand);

			bool kind_ok = asm_operand_kind_fits(dst, src);

			// Bias toward wider register slots so an r64 form outranks an otherwise-equal r32 form.
			width_pref += cast(int)asm_ctx->operand_type_bit_width(type);

			bool spot_ok = false;
			AsmMismatch m = AsmMismatch_None;
			if (kind_ok) {
				bool mem_unsized = (src == AsmOperand_Memory) && are_types_identical(operand->type, t_rawptr);

				if (dst == AsmOperand_Register_Or_Memory && src == AsmOperand_Memory && mem_unsized) {
					spot_ok = true; // memory form accepts memory; no size check
				} else {
					i32 wb_ = 0, gb_ = 0;
					spot_ok = check_asm_operand_size_class(asm_ctx, type, operand, &m, &wb_, &gb_);
					if (!spot_ok && (m == AsmMismatch_Size || m == AsmMismatch_ImmRange) && wb_ > 0 && gb_ > 0) {
						int d = cast(int)wb_ - cast(int)gb_;
						width_dist += (d < 0) ? -d : d;
					}
				}
				if (spot_ok && src == AsmOperand_Memory &&
				    !check_asm_memory_disp_fits(asm_ctx, form, type, operand, tmpl_entity->AsmTemplate.decls, nullptr, nullptr, nullptr)) {
					spot_ok = false;
					m = AsmMismatch_DispRange;
				}
				if (dst == AsmOperand_Immediate) {
					int in_range = check_asm_immediate_table_range(asm_ctx, form, type, operand, nullptr, nullptr);
					if (in_range >= 0) {
						spot_ok = in_range == 1;
						m = spot_ok ? AsmMismatch_None : AsmMismatch_ImmBounds;
					}
				}
			}

			if (spot_ok) {
				score += 2;
				valid_spots[i] = true;
			} else if (kind_ok && m != AsmMismatch_NamedReg) {
				// A slot wanting a named hardware register is not a near miss for anything
				// else, so it must not outrank a form that merely has the widths wrong.
				score += 1; // kind matched, only value/size/class failed
			}
		}

		if (score == operands.count * 2) {
			matched = true;
			valid_form_index = form_index;
			break;
		}

		// Lexicographic rank: score desc, then width_dist asc, then width_pref desc.
		bool better = false;
		if (score != best_score) {
			better = score > best_score;
		} else if (width_dist != best_dist) {
			better = width_dist < best_dist;
		} else {
			better = width_pref > best_pref;
		}
		if (better) {
			best_score = score;
			best_dist  = width_dist;
			best_pref  = width_pref;
			best_form  = form_index;
		}
	}

	if (operands.count < min_count || operands.count > max_count) {
		ERROR_BLOCK();
		if (min_count == max_count) {
			error(instr->name, "The asm instruction '%.*s' expects %d operands, got %td", LIT(name), max_count, operands.count);
		} else {
			error(instr->name, "The asm instruction '%.*s' expects %d..=%d operands, got %td", LIT(name), min_count, max_count, operands.count);
		}
		print_possible_forms();
		return false;
	}

	if (matched) {
		if (valid_form_index >= 0 && previous_prefix > 0) {
			auto &form = forms[valid_form_index];

			bool requires_memory_dest = false;
			if (asm_ctx->prefix_kind_okay(previous_prefix, form, &requires_memory_dest)) {
				if (operands.count != 0 && determine_asm_operand_kind(&operands[0]) != AsmOperand_Memory) {
					error(previous_prefix_instr ? previous_prefix_instr : instr->name,
					      "Asm prefix requires '%.*s' to have a memory destination operand", LIT(name));
				}
			}
		}

		GB_ASSERT(tmpl_entity->kind == Entity_AsmTemplate);
		auto *ate = &tmpl_entity->AsmTemplate;

		GB_ASSERT(valid_form_index >= 0);
		instr->mnemonic = mnemonic;
		instr->valid_form_index = cast(i32)valid_form_index;

		check_operand_constraints(asm_ctx, operands, mnemonic, name);

		// A register's `.flag` (an RSP vector element) must fit the slot it fills. Only a
		// flag the table accepted (check_register) is checked here; check_register has
		// reported every other one. A slot that needs a flag says so when it has none.
		for_array(oi, operands) {
			Ast *e = operands[oi].expr;
			if (e != nullptr && e->kind == Ast_AsmRegister && e->AsmRegister.flag.kind != Token_Ident) {
				auto slot = operand_slot_type(forms[valid_form_index], cast(int)oi);
				if (char const *why = asm_hook_register_missing_flag_reason(asm_ctx, slot, 0)) {
					error(e, "'%.*s' operand-%td %%%.*s %s", LIT(name), oi, LIT(e->AsmRegister.name.string), why);
				}
				continue;
			}
			if (e != nullptr && e->kind == Ast_Ident && e->tav.mode != Addressing_Constant) {
				// a bare name has no flag; it takes one spelled as a register (%name.flag)
				auto slot = operand_slot_type(forms[valid_form_index], cast(int)oi);
				if (char const *why = asm_hook_register_missing_flag_reason(asm_ctx, slot, 0)) {
					error(e, "'%.*s' operand-%td '%.*s' %s; write the lane on the name, %%%.*s.e0",
					      LIT(name), oi, LIT(e->Ident.token.string), why, LIT(e->Ident.token.string));
				}
				continue;
			}
			if (e == nullptr || e->kind != Ast_AsmRegister || e->AsmRegister.flag.kind != Token_Ident ||
			    e->AsmRegister.name.string == "flags" ||
			    !asm_hook_register_accepts_flag(asm_ctx, asm_ctx->register_lookup(e->AsmRegister.name.string), e->AsmRegister.flag.string, 0)) {
				continue;
			}
			auto slot = operand_slot_type(forms[valid_form_index], cast(int)oi);
			if (char const *why = asm_hook_register_flag_reject_reason(asm_ctx, slot, e->AsmRegister.flag.string, 0)) {
				error(e->AsmRegister.flag, "'.%.*s' on %%%.*s %s", LIT(e->AsmRegister.flag.string), LIT(e->AsmRegister.name.string), why);
			}
		}


		// NOTE(bill): The scaled-index shift must equal log2(transfer size) on targets that require it
		// e.g. on AArch64 register-offset loads/stores.
		// Generic: forms with form_transfer_bytes()==0, or operands with no constant scale, impose nothing.
		{
			u16 tb = asm_ctx->form_transfer_bytes(forms[valid_form_index]);
			if (asm_check_arch() == TargetArch_arm64 && tb != 0) {
				i64 want = 0;
				{
					u16 b = tb;
					while (b > 1) {
						b >>= 1;
						want++;
					}
				}
				for_array(oi, operands) {
					Ast *e = operands[oi].expr;
					if (e == nullptr || e->kind != Ast_AsmMemoryOperand) {
						continue;
					}
					auto *m = &e->AsmMemoryOperand;
					if (m->classify.scale == nullptr || m->classify.scale->tav.mode != Addressing_Constant) {
						continue;
					}
					i64 raw = exact_value_to_i64(exact_value_to_integer(m->classify.scale->tav.value()));
					// Normalise the '*' form to a shift amount; '<<'/'>>' are already shifts.
					i64 shift = raw;
					if (m->classify.scale_op.kind == Token_Mul) {
						switch (raw) {
						case 1:  shift = 0;  break;
						case 2:  shift = 1;  break;
						case 4:  shift = 2;  break;
						case 8:  shift = 3;  break;
						case 16: shift = 4;  break;
						default: shift = -1; break;
						}
					}
					// shift 0 (unscaled) is always legal; otherwise it must match log2(size).
					if (shift != 0 && shift != want) {
						if (m->classify.scale_op.kind == Token_Mul) {
							error(m->classify.scale, "'%.*s' scaled-index multiplier must be %lld (the %u-byte transfer size), got %lld",
							      LIT(name), cast(long long)(cast(i64)1 << want), cast(unsigned)tb, cast(long long)raw);
						} else {
							error(m->classify.scale, "'%.*s' scaled-index shift must be %lld (log2 of the %u-byte transfer), got %lld",
							      LIT(name), cast(long long)want, cast(unsigned)tb, cast(long long)shift);
						}
					}
				}
			}
		}
		{
			// NOTE(bill): Feature Gating
			// The matched form may require a target feature (crc32b needs +crc, LSE atomics need +lse, ...).
			// The form carries its Feature. It is satisfied if the feature is globally enabled for the target,
			// OR if this template's own signature declares it via @(require_target_feature) / @(enable_target_feature)
			// see `check_asm_template_feature_is_enabled`
			String feat = asm_ctx->feature_name_from_form(forms[valid_form_index]);
			if (feat.len != 0) {
				bool ok = check_asm_template_feature_is_enabled(tmpl_entity, feat);

				if (!ok) {
					error(instr->name,
					      "'%.*s' requires the target feature '%.*s', which is not enabled; "
					      "enable it on this 'asm' template (e.g. @(enable_target_feature=\"%.*s\")), "
					      "or globally via '-target-features:\"%.*s\"' or a matching micro-architecture",
					      LIT(name), LIT(feat), LIT(feat), LIT(feat));
				}
			}
		}

		// Handle clobbering from mnemonic
		auto clobber = clobber_forms[valid_form_index];

		facts->read_regs = cast(u16)clobber.implicit_rd & asm_ctx->CLOBBER_REGS_NAMED;
		if (clobber.has_control() && asm_check_arch() == TargetArch_mips32be) {
			for_array(i, operands) {
				if (determine_asm_operand_kind(&operands[i]) != AsmOperand_Symbol) {
					continue;
				}
				// Code outside the template may read or write any memory, as for jalr.
				ate->clobber_memory = true;
				ate->is_volatile = true;
				ate->has_observable_side_effect = true;
				if (instr->mnemonic == Asm_mips::M_JAL) {
					facts->calls_symbol = true; // the callee reads the %ra the jal writes, and returns
				} else {
					facts->may_read_all_after = true; // `j sym` hands every register to the code there
				}
			}
			if (instr->mnemonic == Asm_mips::M_ERET) {
				facts->may_read_all_after = true; // the code an exception interrupted
			}
		}

		// NOTE(bill): reads_mem/writes_mem are per-FORM capability bits.
		// A form with an r/m slot (e.g. add r/m32, imm32) carries them even
		// when the operand resolved to a register, e.g. `add x, 123`.
		// Count a real access only when an operand actually resolved to memory,
		// or the access is implicit (no r/m slot exists to carry the bit: movs/stos/...).
		bool has_mem_operand = false;
		bool has_rm_slot     = false;
		auto const &valid_form = forms[valid_form_index];
		for_array(i, operands) {
			if (determine_asm_operand_kind(&operands[i]) == AsmOperand_Memory) {
				has_mem_operand = true;
			}
			AsmOperandKind op_kind = asm_ctx->kind_from_operand_type(operand_slot_type(valid_form, cast(int)i));
			if (op_kind == AsmOperand_Memory || op_kind == AsmOperand_Register_Or_Memory) {
				has_rm_slot = true;
			}
		}
		bool mem_is_real = has_mem_operand || (!has_rm_slot && operands.count > 0) || clobber.has_implicit_mem();

		bool internal_branch = clobber.has_control() && check_asm_instr_targets_internal_label(instr);

		bool effective_side_effects = clobber.implies_side_effects() && !internal_branch;

		ate->clobber_flags  |= clobber.implies_clobber_flags();
		ate->clobber_memory |= clobber.implies_clobber_memory() && mem_is_real;
		ate->is_volatile    |= effective_side_effects;

		ate->has_observable_side_effect |= effective_side_effects;
		ate->has_observable_side_effect |= clobber.writes_mem && mem_is_real;

		// #align_stack only matters if the body makes a call (which requires the stack
		// aligned at the call boundary) or manipulates RSP directly. Plain memory access
		// through a parameter pointer does NOT require stack realignment, so
		// implies_clobber_memory() is intentionally NOT used here.
		if (clobber.is_call_or_mem()) {
			cfg->saw_call_or_mem = true;
		}

		u16 pinned_mask = 0;
		u16 output_pinned_mask = 0;
		for_array(i, ate->decls) {
			u16 bit = asm_decl_resolve_pin_bit(asm_ctx, ate->decls, cast(i32)i);
			pinned_mask |= bit;
			if (ate->decls[i].param_group == AsmTemplateEntityDeclParamGroup_Output) {
				output_pinned_mask |= bit;
			}
		}

		u16 produced = cast(u16)clobber.implicit_wr & asm_ctx->CLOBBER_REGS_NAMED;
		u16 explicit_writes = 0;

		u16 written_ops = cast(u16)clobber.written;
		u16 pinned_param_writes = 0;
		for_array(i, operands) {
			int tslot = user_operand_target_index(cast(int)i);
			if (tslot < 0 || tslot >= 4 || (written_ops & (1u << tslot)) == 0) {
				continue;
			}
			Ast *e = operands[i].expr;
			if (e != nullptr && e->kind == Ast_AsmRegister) {
				u16 b = asm_ctx->clobber_bit_for_reg_name(e->AsmRegister.name.string);
				produced |= b;
				explicit_writes |= b;
				if (char const *why = asm_hook_register_write_reject_reason(asm_ctx, asm_ctx->register_lookup(e->AsmRegister.name.string), 0)) {
					error(e, "'%.*s' writes %%%.*s, which %s", LIT(name), LIT(e->AsmRegister.name.string), why);
				}
				check_asm_literal_register_write(asm_ctx, cfg, ate->decls, name, e);
				continue;
			}
			// NOTE(bill): A lane operand `v[idx]` is an IndexExpr with no entity of its own
			Ast *op_expr = operands[i].expr;
			if (op_expr != nullptr && op_expr->kind == Ast_IndexExpr) {
				op_expr = op_expr->IndexExpr.expr;
			}
			Entity *pe = entity_of_node(op_expr);
			if (pe != nullptr && pe->kind == Entity_Variable) {
				i32 di = -1;
				check_asm_find_group(pe, ate->decls, &di);
				u16 pin_bit = asm_decl_resolve_pin_bit(asm_ctx, ate->decls, di);
				pinned_param_writes |= pin_bit;
				if (!asm_hook_input_parameters_are_writable(asm_ctx, 0)) {
					check_asm_input_parameter_write(cfg, ate->decls, name, di, operands[i].expr);
				}

				// NOTE(bill): A write through a pinned parameter defines its register at the operand's width
				i32 idx = asm_reg_index_from_bit(pin_bit);
				i32 w   = check_asm_operand_bit_width(operands[i].type);
				if (idx >= 0 && w > 0) {
					facts->gen_reg_w.e[idx] = cast(u8)gb_max(cast(i32)facts->gen_reg_w.e[idx], w);
				}
			}
		}

		if (is_pseudo &&
		    asm_check_arch() == TargetArch_riscv64) {
			// Synthesized register sources (e.g. ra in `jal off` -> `jal ra, off`) also
			// write a physical register; record them so ra is treated as produced/clobbered.
			u16 synth = 0;
			for (int i = 0; i < gb_count_of(alias.src); i++) {
				if ((written_ops & (1u << i)) == 0) {
					continue;
				}
				if (alias.src[i] == asm_ctx->AliasSrc_LINK) {
					GB_ASSERT(asm_check_arch() == TargetArch_riscv64);
					synth |= 1<<0; // ClobberReg_RA
				}
			}
			produced        |= synth;
			explicit_writes |= synth;
		}

		facts->gen_regs   = produced | pinned_param_writes;
		facts->gen_flags  = cast(u16)clobber.flags_wr_call();
		facts->read_flags = cast(u16)clobber.flags_rd_call();

		// NOTE(bill): mnemonics such as `xor r, r` / `sub r, r` act as zeroing the destination
		// independent of its prior value: the read is architecturally dead, so it must not count as a use.
		bool self_zeroing = false;
		if (asm_ctx->is_self_zeroing_idiom(cast(u16)mnemonic) && operands.count >= 2) {
			Entity *e0 = entity_of_node(operands[0].expr);
			bool all_same = (e0 != nullptr);
			for (isize k = 1; all_same && k < operands.count; k++) {
				all_same = entity_of_node(operands[k].expr) == e0;
			}
			// also treat literal %reg == %reg as self-zeroing (no entity, compare reg bits)
			if (!all_same && operands[0].expr->kind == Ast_AsmRegister) {
				u16 b0 = asm_ctx->clobber_bit_for_reg_name(operands[0].expr->AsmRegister.name.string);
				all_same = b0 != 0;
				for (isize k = 1; all_same && k < operands.count; k++) {
					all_same = operands[k].expr->kind == Ast_AsmRegister &&
					           asm_ctx->clobber_bit_for_reg_name(operands[k].expr->AsmRegister.name.string) == b0;
				}
			}
			self_zeroing = all_same;
		}


		if (asm_hook_implicit_register_writes_are_full_width(asm_ctx, 0)) {
			u16 implicit_written = cast(u16)clobber.implicit_wr & asm_ctx->CLOBBER_REGS_NAMED;
			for (u16 bit = 1; bit != 0; bit <<= 1) {
				i32 idx = asm_reg_index_from_bit(bit);
				if ((implicit_written & bit) == 0 || idx < 0) {
					continue;
				}
				auto r = asm_ctx->register_lookup(make_string_c(asm_ctx->clobber_reg_bit_name(bit)));
				if (r) {
					facts->gen_reg_w.e[idx] = cast(u8)asm_ctx->reg_size(r);
				}
			}
		}

		for_array(i, operands) { // Sub-register widths for explicit named-register operands
			auto const &op = operands[i];
			Ast *e = op.expr;
			if (e == nullptr || e->kind != Ast_AsmRegister) {
				continue;
			}
			u16 bit = asm_ctx->clobber_bit_for_reg_name(e->AsmRegister.name.string);
			i32 idx = asm_reg_index_from_bit(bit);
			if (idx < 0) {
				continue;
			}
			i32 w = check_asm_operand_bit_width(op.type);
			if (w <= 0) {
				w = 0;
				// Fallback to the register's intrinsic width for a bare %reg.
				auto r = asm_ctx->register_lookup(e->AsmRegister.name.string);
				if (r) {
					w = asm_ctx->reg_size(r);
				}
			}
			if (w == 0) {
				continue;
			}
			int tslot = user_operand_target_index(cast(int)i);
			if (0 <= tslot && tslot < 4) {
				if (!self_zeroing && cast(u16)clobber.read & (1u << tslot)) {
					facts->read_reg_w.e[idx] = cast(u8)w;
					facts->read_regs |= bit; // NOTE(bill): let liveness + coarse rbw see the explicit read
				}
				if (cast(u16)clobber.written & (1u << tslot)) {
					facts->gen_reg_w.e [idx] = cast(u8)w;
				}
			}
		}

		{
			// NOTE(bill): A written register with no operand width, e.g. an implicit write such as RDTSC -> EDX:EAX,
			// is treated as a full-width definition, matching asm_full_kill_mask
			u8 full = cast(u8)asm_check_pointer_bits();
			for (i32 idx = 0; idx < ASM_WIDTH_REG_COUNT; idx++) {
				if ((facts->gen_regs & (1u << idx)) != 0 && facts->gen_reg_w.e[idx] == 0) {
					facts->gen_reg_w.e[idx] = full;
				}
			}
		}


		for_array(i, operands) {
			int slot = user_operand_target_index(cast(int)i);
			if (slot < 0) {
				continue;
			}
			// A pre/post-index memory operand writes back (and reads) its base
			// register. The operand kind is Memory, so the register/lane path below
			// won't see it; record the base's def+use here so liveness sees the
			// cursor advance and a later read of it isn't flagged undefined.
			if (operands[i].expr != nullptr && operands[i].expr->kind == Ast_AsmMemoryOperand) {
				auto *m = &operands[i].expr->AsmMemoryOperand;
				if (m->kind == AsmMemoryOperand_Pre || m->kind == AsmMemoryOperand_Post) {
					Entity *be = entity_of_node(m->classify.base);
					if (be != nullptr && be->kind == Entity_Variable) {
						array_add(&facts->gen_params,  be);
						array_add(&facts->read_params, be);
						i32 bdi = -1;
						check_asm_find_group(be, ate->decls, &bdi);
						check_asm_input_parameter_write(cfg, ate->decls, name, bdi, m->classify.base);
					}
				}
			}
			if (operands[i].expr != nullptr && operands[i].expr->kind == Ast_AsmRegister) {
				// A literal %reg that a parameter is pinned to stands for that parameter
				// (`[r = %a0] { addi %a0, a, 1 }` assigns r). Tracked registers get this
				// through their clobber bit; this covers the rest.
				String reg_name = operands[i].expr->AsmRegister.name.string;
				if (!self_zeroing && (cast(u16)clobber.read & (1u << slot))) {
					i32 di = asm_decl_index_pinned_to_untracked_reg(asm_ctx, ate->decls, reg_name, AsmTemplateEntityDeclParamGroup_Input);
					if (di >= 0) {
						array_add(&facts->read_params, ate->decls[di].entity);
					}
				}
				if (cast(u16)clobber.written & (1u << slot)) {
					i32 di = asm_decl_index_pinned_to_untracked_reg(asm_ctx, ate->decls, reg_name, AsmTemplateEntityDeclParamGroup_Output);
					if (di >= 0) {
						array_add(&facts->gen_params, ate->decls[di].entity);
					}
				}
				continue;
			}

			Entity *pe = entity_of_node(operands[i].expr);
			if (pe == nullptr || pe->kind != Entity_Variable) {
				continue;
			}

			if (!self_zeroing && (cast(u16)clobber.read & (1u << slot))) {
				array_add(&facts->read_params, pe);
			}
			if (cast(u16)clobber.written & (1u << slot)) {
				array_add(&facts->gen_params, pe);
			}


			{ // View aliasing: a view decl shares its source's physical register.
				auto const &decls = ate->decls;
				i32 di = -1;
				check_asm_find_group(pe, decls, &di);
				if (di >= 0 && decls[di].view_of >= 0) {
					i32 src_i = decls[di].view_of;
					Entity *src_e = decls[src_i].entity;
					if (src_e != nullptr) {
						GB_ASSERT_MSG(asm_decl_resolve_pin_bit(asm_ctx, decls, cast(i32)di) == 0 &&
						              asm_decl_resolve_pin_bit(asm_ctx, decls, src_i)      == 0,
						              "view/source share a reg bit; fix the width gate on the reg-bit path, not gen_params");

						// A read of the view is a read of the source
						if (cast(u16)clobber.read & (1u << slot)) {
							i32 di = -1;
							for_array(k, decls) {
								if (decls[k].entity == pe) {
									di = cast(i32)k;
									break;
								}
							}
							if (di >= 0 && decls[di].view_of >= 0 && decls[decls[di].view_of].entity != nullptr) {
								array_add(&facts->read_params, decls[decls[di].view_of].entity);
							} else {
								array_add(&facts->read_params, pe);
							}
						}

						// A write of the view defines the source only if it covers the parent
						if (cast(u16)clobber.written & (1u << slot)) {
							i32 parent_w = check_asm_operand_bit_width(src_e->type);
							if (decls[di].view_bits == 32 || decls[di].view_bits == parent_w) {
								array_add(&facts->gen_params, src_e);
							}
						}
					}
				}
			}
		}

		{
			// Registers this form clobbers implicitly (RDTSC->RAX:RDX, etc.), for the
			// redundant-#clobber hint. Union across the template; pinned regs excluded
			// so a legitimate output pin is never called "redundant".
			u16 implicit_wr = cast(u16)clobber.implicit_wr & asm_ctx->CLOBBER_REGS_NAMED;
			cfg->implicit_clobbered_regs |= implicit_wr & ~pinned_mask;

			// Approximate staleness. An output that was explicitly produced (literal %reg write)
			// and is later implicitly clobbered — without this same instruction re-producing it —
			// is marked stale. Explicit re-production clears it. Implicitly-produced outputs
			// (RDTSC->RDX) are never tracked, so they never false-fire.
			cfg->explicitly_produced_regs |= explicit_writes;
			cfg->stale_outputs            &= ~explicit_writes;
			cfg->stale_outputs |= implicit_wr & cfg->explicitly_produced_regs & ~explicit_writes;
		}

		{
			// Terminality for a #diverging template: this instruction ends straight-line
			// flow off the end (jmp/ret/etc. -> CONTROL, hlt/ud2 -> HALT). A conditional
			// branch does NOT terminate (it can fall through), so require that the form
			// is not merely CONTROL-with-fallthrough. We approximate "unconditional" as
			// CONTROL|HALT with no explicit label/operand fallthrough below.

			bool control = clobber.has_control();
			bool halt    = clobber.has_halt();
			// A conditional branch reads a flag and can fall through -> not terminal.
			bool conditional = clobber.is_conditional(valid_form);

			facts->is_control = control;
			facts->is_conditional = conditional;
			facts->is_terminal = halt || (control && !conditional);
		}
		{
			// Delay slots, used only for a #noreorder template (check_asm_cfg_build).
			facts->delay_slot = asm_hook_delay_slot_flags(asm_ctx, instr->mnemonic, clobber, 0);

			i64 imm = 0;
			bool imm_known = false;
			if (operands.count > 0) {
				Operand const &last_op = operands[operands.count-1];
				if (last_op.mode == Addressing_Constant && last_op.value.kind == ExactValue_Integer) {
					imm = exact_value_to_i64(last_op.value);
					imm_known = true;
				}
			}
			facts->slot_reject_reason = asm_hook_delay_slot_multiword_reason(asm_ctx, instr->mnemonic, imm_known ? &imm : nullptr, 0);

			// A $-immediate displacement is not range-checked, so the assembler may expand
			// the access into several words through the destination or $at.
			for_array(i, operands) {
				Ast *e = operands[i].expr;
				if (facts->slot_reject_reason != nullptr || e == nullptr || e->kind != Ast_AsmMemoryOperand) {
					continue;
				}
				for (Ast *term : e->AsmMemoryOperand.terms) {
					if (term == nullptr || term->kind != Ast_AsmMemoryTerm) {
						continue;
					}
					Entity *pe = entity_of_node(term->AsmMemoryTerm.operand);
					if (pe != nullptr && pe->kind == Entity_Variable &&
					    check_asm_find_kind(pe, ate->decls) == AsmTemplateEntityDecl_Immediate) {
						facts->slot_reject_reason = "a memory operand with a $ immediate displacement may assemble to several instructions";
						break;
					}
				}
			}
		}
		// NOTE(bill): an output's register is already declared as written.
		// Clobbering it as well lets LLVM drop the moves into it of an input tied to that output.
		asm_ctx->clobber_implicit_regs(&ate->clobber_registers_set, produced & ~output_pinned_mask);

		// Purity inference
		if (cfg->can_be_pure) {
			// NOTE(bill): Only the first violating instruction is recorded
			// The later ones don't overwrite the reason.
			char const *why = nullptr;

			if (clobber.writes_mem && mem_is_real) {
				why = "it writes to memory";
			} else if (clobber.reads_mem && mem_is_real) {
				// A load's result depends on memory, which is not a value input.
				why = "it reads from memory";
			} else if (clobber.is_nondeterministic() ||
			           (is_pseudo && alias.is_nondeterministic())) {
				// rdtsc/rdrand/cpuid on x86
				// counter/entropy CSR reads on RISC-V.
				why = "it is nondeterministic";
			} else if (clobber.implies_clobber_memory() && mem_is_real) {
				why = "it accesses memory the compiler cannot see";
			} else if (effective_side_effects) {
				why = "it has an observable side effect";
			} else if (!internal_branch && clobber.has_control()) {
				// Internal jmp/jcc/ret over the template's own labels stays pure; a call
				// or an indirect/external transfer does not.
				why = "it possibly transfers control outside the inline 'asm' template";
			}

			if (why != nullptr) {
				cfg->can_be_pure        = false;
				cfg->impure_reason      = why;
				cfg->impure_reason_node = instr->name;
			}

			// NOTE(bill): return true even on a purity test because the instruction is still good
		}
		return true;
	}

	// NOTE(bill): Failure path
	enum { MAX_VARIANT_COUNT = 8 };
	AsmMismatch mismatch [MAX_VARIANT_COUNT] = {};
	i32         want_bits[MAX_VARIANT_COUNT] = {};
	i32         got_bits [MAX_VARIANT_COUNT] = {};
	i64         disp_val [MAX_VARIANT_COUNT] = {};
	i64         disp_min [MAX_VARIANT_COUNT] = {}; // also an immediate's declared range (AsmMismatch_ImmBounds)
	i64         disp_max [MAX_VARIANT_COUNT] = {};
	i64         disp_scale[MAX_VARIANT_COUNT] = {};
	if (best_form >= 0) {
		auto &form = forms[best_form];
		for_array(i, operands) {
			auto type = operand_slot_type(form, cast(int)i);
			AsmOperandKind dst = asm_ctx->kind_from_operand_type(type);
			AsmOperandKind src = determine_asm_operand_kind(&operands[i]);

			possible_kinds      [i] = dst;
			possible_class_kinds[i] = asm_ctx->reg_class_from_operand_type(type);

			bool kind_ok = asm_operand_kind_fits(dst, src);
			if (!kind_ok) {
				valid_spots[i] = false;
			} else {
				AsmMismatch m = AsmMismatch_None;
				i32 wb_ = 0;
				i32 gb_ = 0;
				bool ok = check_asm_operand_size_class(asm_ctx, type, &operands[i], &m, &wb_, &gb_);
				if (ok && src == AsmOperand_Memory && i < MAX_VARIANT_COUNT &&
				    !check_asm_memory_disp_fits(asm_ctx, form, type, &operands[i], tmpl_entity->AsmTemplate.decls,
				                                &disp_val[i], &disp_min[i], &disp_max[i])) {
					ok = false;
					m  = AsmMismatch_DispRange;
					disp_scale[i] = asm_hook_memory_disp_scale(asm_ctx, form, type, 0);
				}
				if (dst == AsmOperand_Immediate && i < MAX_VARIANT_COUNT) {
					int in_range = check_asm_immediate_table_range(asm_ctx, form, type, &operands[i], &disp_min[i], &disp_max[i]);
					if (in_range >= 0) {
						ok = in_range == 1;
						m  = ok ? AsmMismatch_None : AsmMismatch_ImmBounds;
					}
				}
				valid_spots[i] = ok;
				if (!ok && i < MAX_VARIANT_COUNT) {
					mismatch[i]  = m;
					want_bits[i] = wb_;
					got_bits[i]  = gb_;
				}
			}
		}
	}

	begin_error_block();

	bool nearly = best_score >= gb_max(operands.count*2 - 2, 0);
	if (nearly) {
		error(instr->name, "'%.*s' operands nearly matched the expected encoding forms", LIT(name));
	} else {
		error(instr->name, "'%.*s' operands matched none of the expected encoding forms", LIT(name));
	}

	for_array(i, valid_spots) {
		if (valid_spots[i] || i >= operands.count) {
			continue;
		}
		auto dst = possible_kinds[i];
		AsmOperandKind src = determine_asm_operand_kind(&operands[i]);

		AsmRegClass dst_reg_class = possible_class_kinds[i];
		AsmRegClass src_reg_class = check_asm_reg_class_from_type(operands[i].type);

		AsmMismatch m = (i < MAX_VARIANT_COUNT) ? mismatch[i] : AsmMismatch_None;

		end_error_block();
		begin_error_block();

		if (m == AsmMismatch_DispRange && disp_scale[i] > 1 &&
		    disp_min[i] <= disp_val[i] && disp_val[i] <= disp_max[i]) {
			error(operands[i].expr, "'%.*s' operand-%td memory displacement %lld is not a multiple of the %lld-byte access size",
			      LIT(name), i, cast(long long)disp_val[i], cast(long long)disp_scale[i]);
		} else if (m == AsmMismatch_DispRange) {
			gbString range = asm_describe_range(disp_min[i], disp_max[i], "offset");
			error(operands[i].expr, "'%.*s' operand-%td memory displacement %lld does not fit in %s",
			      LIT(name), i, cast(long long)disp_val[i], range);
			gb_string_free(range);
		} else if (m == AsmMismatch_ImmBounds) {
			gbString range = asm_describe_range(disp_min[i], disp_max[i], "immediate");
			gbString vs    = exact_value_to_string(operands[i].value);
			error(operands[i].expr, "'%.*s' operand-%td immediate %s does not fit in %s",
			      LIT(name), i, vs, range);
			gb_string_free(vs);
			gb_string_free(range);
		} else if (m == AsmMismatch_ImmRange) {
			ExactValue ev = operands[i].value;
			gbString vs = exact_value_to_string(ev);
			i32 bits_required = 0;
			check_asm_immediate_value_fits(ev, want_bits[i], &bits_required, nullptr);
			if (bits_required > 0) {
				error(operands[i].expr, "'%.*s' operand-%td is a %d-bit immediate value, but the value %s does not fit in the %d-bit immediate this form encodes",
				      LIT(name), i, bits_required, vs, cast(int)want_bits[i]);
			} else {
				error(operands[i].expr, "'%.*s' operand-%td is an immediate value, but the value %s does not fit in the %d-bit immediate this form encodes",
				      LIT(name), i, vs, cast(int)want_bits[i]);
			}
			gb_string_free(vs);
		} else if (m == AsmMismatch_ImmType) {
			error(operands[i].expr, "'%.*s' operand-%td: a floating-point constant cannot be used as an immediate",
			      LIT(name), i);
		} else if (m == AsmMismatch_Size && want_bits[i] && got_bits[i]) {
			error(operands[i].expr, "'%.*s' operand-%td has the wrong size: expected a %u-bit %.*s operand, got %u-bit",
			      LIT(name), i,
			      cast(unsigned)want_bits[i], LIT(asm_reg_class_strings[dst_reg_class]),
			      cast(unsigned)got_bits[i]);
		} else if (m == AsmMismatch_Class) {
			error(operands[i].expr, "'%.*s' operand-%td is in the wrong register class, expected %d-bit %.*s %.*s, got %d-bit %.*s %.*s",
			      LIT(name), i,
			      want_bits[i], LIT(asm_reg_class_strings[dst_reg_class]), LIT(asm_operand_kind_strings[dst]),
			      got_bits[i],  LIT(asm_reg_class_strings[src_reg_class]), LIT(asm_operand_kind_strings[src]));
		} else if (m == AsmMismatch_LiteralReg) {
			auto slot = operand_slot_type(forms[best_form], cast(int)i);
			String reg = operands[i].expr->AsmRegister.name.string;
			char const *want = asm_hook_literal_register_reject_reason(asm_ctx, slot, asm_ctx->register_lookup(reg), 0);
			error(operands[i].expr, "'%.*s' operand-%td cannot be %%%.*s, it must be %s",
			      LIT(name), i, LIT(reg), want ? want : "a different register");
		} else if (m == AsmMismatch_NamedReg) {
			auto slot = operand_slot_type(forms[best_form], cast(int)i);
			String cls = asm_ctx->named_reg_class_string(asm_ctx->operand_type_named_reg_class(slot));
			Ast *e = operands[i].expr;
			Entity *pe = entity_of_node(e);
			if (e->kind == Ast_AsmRegister) {
				error(e, "'%.*s' operand-%td must be a named %.*s register, got %%%.*s",
				      LIT(name), i, LIT(cls), LIT(e->AsmRegister.name.string));
			} else if (pe != nullptr && pe->kind == Entity_Variable && asm_hook_unpinned_parameter_reason(asm_ctx, 0) != nullptr) {
				// every parameter is pinned (an @(rsp) template), and none to a named-only register
				error(e, "'%.*s' operand-%td must be a named %.*s register, got the parameter '%.*s', whose pinned register cannot be one",
				      LIT(name), i, LIT(cls), LIT(pe->token.string));
			} else if (pe != nullptr && pe->kind == Entity_Variable) {
				error(e, "'%.*s' operand-%td must be a named %.*s register, got the parameter '%.*s', which the compiler allocates",
				      LIT(name), i, LIT(cls), LIT(pe->token.string));
			} else {
				error(e, "'%.*s' operand-%td must be a named %.*s register, got a %.*s",
				      LIT(name), i, LIT(cls), LIT(asm_operand_kind_strings[src]));
			}
		} else if (dst == AsmOperand_Immediate) {
			error(operands[i].expr, "'%.*s' operand-%td must be an assemble-time constant or a $ immediate parameter, got a %.*s",
			      LIT(name), i, LIT(asm_operand_kind_strings[src]));
		} else if (dst) {
			error(operands[i].expr, "'%.*s' operand-%td has an invalid kind, expected %.*s operand",
			      LIT(name), i, LIT(asm_operand_kind_expected_strings[dst]));
		} else {
			error(operands[i].expr, "'%.*s' operand-%td has an invalid kind", LIT(name), i);
		}
	}

	if (nearly && best_form >= 0) {
		print_closest_form(best_form);
	} else {
		print_possible_forms();
	}
	end_error_block();

	return false;
}


enum AsmTermCategory : u8 {
	AsmTermCategory_Other,
	AsmTermCategory_Register,
	AsmTermCategory_Const,
	AsmTermCategory_Immediate,
	AsmTermCategory_Label,
};

gb_internal AsmTermCategory check_asm_mem_term_category(Operand *o, Array<AsmTemplateEntityDecl> const &decls) {
	if (o == nullptr || o->expr == nullptr) {
		return AsmTermCategory_Other;
	}
	if (o->expr->kind == Ast_AsmLabelDecl) {
		return AsmTermCategory_Label;
	}
	if (o->expr->kind == Ast_AsmRegister) {
		return AsmTermCategory_Register;
	}
	if (o->mode == Addressing_Constant) {
		return AsmTermCategory_Const;
	}
	Entity *pe = entity_of_node(o->expr);
	if (o->mode == Addressing_Value && asm_entity_is_symbol(pe)) {
		return AsmTermCategory_Label; // MIPS `[%gp + sym]`; elsewhere the operand was already rejected
	}
	if (pe != nullptr && pe->kind == Entity_Variable) {
		switch (check_asm_find_kind(pe, decls)) {
		case AsmTemplateEntityDecl_Immediate:
			return AsmTermCategory_Immediate;
		case AsmTemplateEntityDecl_Register:
		case AsmTemplateEntityDecl_Memory:
			return AsmTermCategory_Register;
		}
	}
	return AsmTermCategory_Other;
}

gb_internal bool rsp_template_routine_operand(CheckerContext *ctx, Entity *tmpl, Operand *operand, Ast *expr); // check_asm_rsp.cpp
gb_internal bool rsp_template_label_operand(CheckerContext *ctx, Entity *tmpl, Operand *operand, Ast *expr); // check_asm_rsp.cpp

template <typename AsmCtx>
gb_internal void check_asm_instruction_operand(AsmCtx *asm_ctx, CheckerContext *ctx, Entity *entity, Operand *operand, Ast *expr, bool allow_memory_operands) {
	if (expr == nullptr) {
		return;
	}

	operand->expr = expr;
	operand->mode = Addressing_Invalid;
	operand->type = t_invalid;

	GB_ASSERT(entity->kind == Entity_AsmTemplate);
	auto *ate = &entity->AsmTemplate;

	Scope *param_scope = ate->param_scope;
	Scope *label_scope = ate->label_scope;

	if (ate->arch == AsmTemplateArch_Rsp && rsp_template_label_operand(ctx, entity, operand, expr)) {
		return; // `(t).label`: a label of another whole RSP Microcode
	}

	switch (expr->kind) {
	case_ast_node(ue, UnaryExpr, expr);
		check_expr(ctx, operand, expr);
		if (operand->mode != Addressing_Constant) {
			error(expr, "Asm operands within unary operands (+ - ~) can only compile time constants");
		}
		return;
	case_end;
	case_ast_node(pe, ParenExpr, expr);
		if (ate->arch == AsmTemplateArch_Rsp && rsp_template_routine_operand(ctx, entity, operand, expr)) {
			return;
		}
		check_expr(ctx, operand, expr);
		if (operand->mode != Addressing_Constant) {
			error(expr, "Asm operands within parentheses must be compile time constants");
			return;
		}

		Ast *inner = pe->expr;
		bool trivial = false;
		switch (inner->kind) {
		case Ast_BasicLit:
		case Ast_Ident:
			trivial = true;
			break;
		case Ast_UnaryExpr:
			// `(-3)` / `(~x)` — a unary on an atom parses fine unparenthesised.
			trivial = inner->UnaryExpr.expr->kind == Ast_BasicLit ||
			          inner->UnaryExpr.expr->kind == Ast_Ident;
			break;
		}
		if (trivial) {
			warning(expr, "Redundant parentheses around a single asm operand; the parentheses can be removed");
		}

		return;
	case_end;

	case_ast_node(i, Ident, expr);
		Entity *found = scope_lookup_current(param_scope, i->interned, i->hash);
		if (found != nullptr) {
			i->entity = found;
			operand->mode = Addressing_Value;
			operand->type = found->type;
			return;
		}
		found = scope_lookup(param_scope->parent, i->interned, i->hash);
		if (found == nullptr) {
			u32 cond_code = 0;
			if (asm_ctx->is_cond_code_name(i->token.string, &cond_code)) {
				// A condition code (e.g. `eq` in `csinc r, a, b, eq`) is not built-in:
				// condition codes are ordinary constants in Odin. Point the user at the
				// fix rather than the generic "undeclared" message.
				char bits[5] = {
					char('0' + ((cond_code >> 3) & 1)),
					char('0' + ((cond_code >> 2) & 1)),
					char('0' + ((cond_code >> 1) & 1)),
					char('0' + ( cond_code       & 1)),
					0,
				};
				error(expr, "Condition code '%.*s' is not defined in scope. Condition codes are ordinary constants in Odin, "
				            "define it e.g. `%.*s :: 0b%s` (%u)",
				            LIT(i->token.string), LIT(i->token.string), bits, cond_code);

				// NOTE(bill): Add this here to improve error propagation because this is the most likely result
				operand->mode  = Addressing_Constant;
				operand->value = exact_value_i64(cond_code);
				operand->type  = t_untyped_integer;

				add_type_and_value(ctx, expr, operand->mode, operand->type, operand->value);

				return;
			}
			error(expr, "Undeclared asm parameter or constant '%.*s'", LIT(i->token.string));
			return;
		}

		// NOTE(bill): resolved like any other identifier, as the constant may not have been checked yet,
		// e.g. one declared later in the same block, or one in a lazy file
		found = resolve_alias_entity(ctx, found, nullptr);
		if (asm_entity_is_symbol(found) && ate->arch == AsmTemplateArch_Target && asm_check_arch() == TargetArch_mips32be) {
			GB_ASSERT(ctx->scope == param_scope->parent);
			check_ident(ctx, operand, expr, nullptr, nullptr, false);
			if (operand->mode == Addressing_Invalid) {
				return;
			}
			if (found->kind == Entity_Procedure && is_type_polymorphic(found->type)) {
				error(expr, "A polymorphic proc '%.*s' cannot be named within an 'asm' template", LIT(i->token.string));
				operand->mode = Addressing_Invalid;
				return;
			}
			i->entity = found;
			if (ate->symbols.data == nullptr) {
				array_init(&ate->symbols, heap_allocator());
			}
			bool seen = false;
			for (Entity *s : ate->symbols) {
				seen |= s == found;
			}
			if (!seen) {
				array_add(&ate->symbols, found);
			}
			operand->mode = Addressing_Value;
			return;
		}
		if (found->kind == Entity_Constant) {
			GB_ASSERT(ctx->scope == param_scope->parent);
			check_ident(ctx, operand, expr, nullptr, nullptr, false);
			if (operand->mode == Addressing_Invalid) {
				// NOTE(bill): already reported, e.g. an illegal declaration cycle
				return;
			}
		}
		if (operand->mode != Addressing_Constant) {
			error(expr, "Only asm parameters or constants are allowed to be used within an 'asm' template");
			operand->mode = Addressing_Invalid;
			operand->type = t_invalid;
			return;
		}

		add_type_and_value(ctx, expr, operand->mode, operand->type, operand->value);
		return;
	case_end;
	case_ast_node(bl, BasicLit, expr);
		check_expr(ctx, operand, expr);
		return;
	case_end;
	case_ast_node(asm_reg, AsmRegister, expr);
		check_register(asm_ctx, operand, asm_reg);
		return;
	case_end;
	case_ast_node(mem_op, AsmMemoryOperand, expr);
		operand->type = t_rawptr;
		operand->mode = Addressing_Value;

		if (!allow_memory_operands) {
			break;
		}

		Operand segment_override = {};
		check_asm_instruction_operand(asm_ctx, ctx, entity, &segment_override, mem_op->segment_override, false);

		if (segment_override.expr == nullptr) {
			// okay
		} else if (segment_override.expr->kind == Ast_AsmRegister) {
			String reg_name = segment_override.expr->AsmRegister.name.string;
			auto reg = asm_ctx->register_lookup(reg_name);
			if (!asm_ctx->reg_is_segment(cast(u16)reg)) {
				gbString s = expr_to_string(segment_override.expr);
				error(segment_override.expr, "A segment override must be a selector register parameter, got %s", s);
				gb_string_free(s);
			}
		} else {
			gbString s = expr_to_string(segment_override.expr);
			error(segment_override.expr, "A segment override must be a selector register parameter, got %s", s);
			gb_string_free(s);
		}

		switch (mem_op->kind) {
		case AsmMemoryOperand_Default:
			break;
		case AsmMemoryOperand_Pre:
		case AsmMemoryOperand_Post:
			if (asm_check_arch() != TargetArch_arm64) {
				error(expr, "#pre/#post asm memory operands are not supported by the target platform");
			}
			break;
		}


		Operand base  = {};
		Operand index = {};
		Operand scale = {};
		Operand disp  = {};
		Token   scale_op = {};
		i64  disp_total     = 0;
		bool has_disp_const = false;
		Ast *disp_host      = nullptr; // node to host a folded constant displacement
		Ast *label_node     = nullptr;
		bool class_ok       = true;

		for (Ast *term_ast : mem_op->terms) {
			if (term_ast == nullptr || term_ast->kind != Ast_AsmMemoryTerm) {
				continue;
			}
			ast_node(term, AsmMemoryTerm, term_ast);
			bool neg = term->op.kind == Token_Sub;

			Operand o = {};
			check_asm_instruction_operand(asm_ctx, ctx, entity, &o, term->operand, false);
			AsmTermCategory operand_cat = check_asm_mem_term_category(&o, ate->decls);

			if (term->scale != nullptr) {
				Operand s = {};
				check_asm_instruction_operand(asm_ctx, ctx, entity, &s, term->scale, false);
				AsmTermCategory scale_cat = check_asm_mem_term_category(&s, ate->decls);

				bool scale_is_const = scale_cat == AsmTermCategory_Const || scale_cat == AsmTermCategory_Immediate;
				if (operand_cat == AsmTermCategory_Register && scale_is_const) {
					// reg*scale -> a genuine scaled index
					if (neg) {
						error(term->operand, "A memory index register cannot be negated");
						class_ok = false;
					} else if (index.expr != nullptr) {
						error(term->operand, "A memory operand may only have a single index register");
						class_ok = false;
					} else {
						index    = o;
						scale    = s;
						scale_op = term->scale_op;
					}
				} else if (operand_cat == AsmTermCategory_Const && scale_cat == AsmTermCategory_Const &&
				           o.value.kind == ExactValue_Integer && s.value.kind == ExactValue_Integer) {
					i64 iv = exact_value_to_i64(o.value);
					i64 sv = exact_value_to_i64(s.value);
					i64 v  = 0;
					// TODO(bill): should this be in big-int math or not?
					switch (term->scale_op.kind) {
					case Token_Shl:
					case Token_Shr:
						// A shift by a negative amount or by >= the width is undefined;
						// guard it rather than fold UB into the displacement.
						if (sv < 0 || sv >= 64) {
							error(term->scale_op, "A constant shift amount must be within 0 ..< 64, got %lld", cast(long long)sv);
							class_ok = false;
							sv = gb_clamp(sv, 0, 63);
							break;
						}
						v = (term->scale_op.kind == Token_Shl) ? (iv << sv) : (iv >> sv);
						break;
					case Token_Mul:
						v = iv * sv;
						break;
					default:
						error(term->scale_op, "Unknown/unhandled scaling operator '%.*s'", LIT(term->scale_op.string));
						class_ok = false;
						break;
					}
					disp_total += neg ? -v : v;
					has_disp_const = true;
					if (disp_host == nullptr) {
						disp_host = term->operand;
					}
				} else {
					error(term->operand, "A scaled term in a memory operand must be 'register*constant'");
					class_ok = false;
				}
				continue;
			}


			switch (operand_cat) {
			case AsmTermCategory_Register:
				if (neg) {
					error(term->operand, "A base or index register cannot be negated");
					class_ok = false;
				} else if (base.expr == nullptr) {
					base = o;
				} else if (index.expr == nullptr) {
					index = o;
				} else {
					error(term->operand, "A memory operand may have at most a base and an index register");
					class_ok = false;
				}
				break;
			case AsmTermCategory_Const:
				if (o.value.kind == ExactValue_Integer) {
					i64 v = exact_value_to_i64(o.value);
					disp_total += neg ? -v : v;
					has_disp_const = true;
					if (disp_host == nullptr) {
						disp_host = term->operand;
					}
				} else {
					// non-integer constant: let the displacement check below report it
					disp = o;
				}
				break;
			case AsmTermCategory_Immediate:
				// A $-immediate parameter is a legal assemble-time displacement.
				if (disp.expr != nullptr) {
					error(term->operand, "A memory operand may only have a single immediate displacement");
					class_ok = false;
				} else {
					disp = o;
				}
				break;
			case AsmTermCategory_Label:
				if (label_node != nullptr) {
					error(term->operand, "A memory operand may only reference a single label");
					class_ok = false;
				} else {
					label_node = term->operand;
					disp       = o;
				}
				break;
			default:
				{
					gbString s = expr_to_string(term->operand);
					error(term->operand, "Invalid term in a memory operand, got %s", s);
					gb_string_free(s);
					class_ok = false;
				}
				break;
			}
		}

		// Materialise a single displacement operand from the folded constant, unless a
		// label or immediate already occupies the displacement.
		if (disp.expr == nullptr && has_disp_const && disp_host != nullptr) {
			ExactValue folded = exact_value_i64(disp_total);
			add_type_and_value(ctx, disp_host, Addressing_Constant, t_untyped_integer, folded);
			disp.expr  = disp_host;
			disp.mode  = Addressing_Constant;
			disp.type  = t_untyped_integer;
			disp.value = folded;
		}

		mem_op->classify.base           = base.expr;
		mem_op->classify.index          = index.expr;
		mem_op->classify.scale          = scale.expr;
		mem_op->classify.scale_op       = scale_op;
		mem_op->classify.label          = label_node;
		mem_op->classify.disp_total     = disp_total;
		mem_op->classify.has_disp_const = has_disp_const;
		mem_op->classify.ok             = class_ok;

		if (label_node != nullptr && ate->arch == AsmTemplateArch_Target && asm_check_arch() == TargetArch_mips32be) {
			// MIPS reaches a symbol through memory only as `[%gp + sym]`: its %gp_rel offset, as GAS does for small data.
			bool gp_base = base.expr != nullptr && base.expr->kind == Ast_AsmRegister &&
			               (base.expr->AsmRegister.name.string == "gp" || base.expr->AsmRegister.name.string == "28");
			Entity *sym = entity_of_node(label_node);
			bool negated = false;
			for (Ast *term_ast : mem_op->terms) {
				if (term_ast != nullptr && term_ast->kind == Ast_AsmMemoryTerm && term_ast->AsmMemoryTerm.operand == label_node) {
					negated = term_ast->AsmMemoryTerm.op.kind == Token_Sub;
				}
			}
			if (!asm_entity_is_symbol(sym)) {
				error(label_node, "A MIPS memory operand cannot name a template label");
				mem_op->classify.ok = false;
			} else if (sym->kind == Entity_Procedure) {
				error(label_node, "A MIPS memory operand names a variable, not the proc '%.*s'", LIT(sym->token.string));
				mem_op->classify.ok = false;
			} else if (negated || !gp_base || index.expr != nullptr || has_disp_const || mem_op->terms.count != 2) {
				error(expr, "A MIPS memory operand names a symbol only as '[%%gp + symbol]'");
				mem_op->classify.ok = false;
			}
		}

		// Defensive: a well-formed memory operand always classifies to at least one
		// of base / index / label / displacement. If none is set, the term list
		// reached the checker empty or malformed — e.g. a bare `[reg]` whose sole
		// term the parser dropped (it pushes terms only inside the +/- loop). Catch
		// that here rather than silently emitting a memory operand with no address.
		GB_ASSERT_MSG(!(base.expr == nullptr && index.expr == nullptr &&
		                label_node == nullptr && !has_disp_const && disp.expr == nullptr),
		              "asm: memory operand produced no base/index/displacement "
		              "(terms.count = %td); the parser likely dropped a single-term '[operand]'",
		              cast(isize)mem_op->terms.count);

		i32  base_w     = 0;
		i32  index_w    = 0;
		bool have_base  = false;
		bool have_index = false;

		// base: must resolve to a 32/64-bit integer register
		for (int i = 0; base.expr && i == 0; i++) {
			String reg_name = {};
			if (base.expr->kind == Ast_AsmRegister) {
				reg_name = base.expr->AsmRegister.name.string;
				if (check_register(asm_ctx, &base, &base.expr->AsmRegister)) {
					if (char const *why = asm_hook_memory_base_reject_reason(asm_ctx, asm_ctx->register_lookup(reg_name), 0)) {
						error(base.expr, "A memory operand's base cannot be %%%.*s: it %s", LIT(reg_name), why);
						break;
					}
					have_base = check_asm_addr_register(&base, AsmAddr_Base, reg_name, &base_w);
				}
				break;
			}
			Entity *param_entity = entity_of_node(base.expr);
			if (param_entity == nullptr || param_entity->kind != Entity_Variable) {
				gbString s = expr_to_string(base.expr);
				error(base.expr, "A base value must be a register parameter, got %s", s);
				gb_string_free(s);
				break;
			}
			auto kind = check_asm_find_kind(param_entity, ate->decls);
			// A pointer/integer parameter used as an address base lowers to a
			// register operand, so accept both Register and Memory kinds here.
			if (kind != AsmTemplateEntityDecl_Register && kind != AsmTemplateEntityDecl_Memory) {
				gbString s = expr_to_string(base.expr);
				error(base.expr, "A base value must be a register parameter, got %s", s);
				gb_string_free(s);
				break;
			}
			have_base = check_asm_addr_register(&base, AsmAddr_Base, reg_name, &base_w);
		}

		// index: must resolve to a 32/64-bit integer register, and not rsp/esp
		for (int i = 0; index.expr && i == 0; i++) {
			if (index.expr->kind == Ast_AsmRegister) {
				String reg_name = index.expr->AsmRegister.name.string;
				if (check_register(asm_ctx, &index, &index.expr->AsmRegister)) {
					have_index = check_asm_addr_register(&index, AsmAddr_Index, reg_name, &index_w);
				}
				break;
			}
			Entity *param_entity = entity_of_node(index.expr);
			if (param_entity == nullptr || param_entity->kind != Entity_Variable) {
				gbString s = expr_to_string(index.expr);
				error(index.expr, "An index value must be an integer register, got %s", s);
				gb_string_free(s);
				break;
			}
			auto kind = check_asm_find_kind(param_entity, ate->decls);
			if (kind != AsmTemplateEntityDecl_Register && kind != AsmTemplateEntityDecl_Memory) {
				gbString s = expr_to_string(index.expr);
				gbString t = type_to_string(index.type);
				error(index.expr, "An index must be an integer register, got %s of type %s", s, t);
				gb_string_free(t);
				gb_string_free(s);
				break;
			}
			have_index = check_asm_addr_register(&index, AsmAddr_Index, /*reg_name*/{}, &index_w);
		}

		// base and index must be the same width
		// AArch64 register-offset addressing allows a 32-bit index with a 64-bit base
		// (extended-register form: uxtw/sxtw). Other targets require equal widths.
		bool ext_index_ok = asm_check_arch() == TargetArch_arm64 &&
		                    base_w == 64 && index_w == 32;
		if (have_base && have_index && base_w != index_w && !ext_index_ok) {
			Ast *at = base.expr ? base.expr : expr;
			error(at, "A memory operand's base and index registers must be the same width, got a %d-bit base and a %d-bit index",
			      cast(int)base_w, cast(int)index_w);
		}

		// a scale factor is meaningless without an index
		if (scale.expr && !index.expr) {
			error(scale.expr, "A scale factor requires an index register");
		}

		// scale: constant 1/2/4/8, or an immediate parameter
		for (int i = 0; scale.expr && i == 0; i++) {
			if (!is_type_integer(scale.type)) {
				gbString s = expr_to_string(scale.expr);
				error(scale.expr, "A scale must be a constant integer or an immediate, got %s", s);
				gb_string_free(s);
				break;
			}
			if (scale.mode == Addressing_Constant) {
				gbString s = exact_value_to_string(scale.value);
				defer (gb_string_free(s));
				if (scale.value.kind != ExactValue_Integer) {
					error(scale.expr, "A scale must be a constant integer or an immediate, got %s", s);
					break;
				} else {
					i64 v = exact_value_to_i64(scale.value);

					Token op = scale_op;
					switch (op.kind) {
					case Token_Mul:
						switch (v) {
						case 1: case 2: case 4: case 8:
							// okay
							break;
						default:
							error(scale.expr, "A scale using '*' must be a constant integer or an immediate with the value 1, 2, 4, or 8, got %s", s);
							break;
						}
						break;
					case Token_Shl:
					case Token_Shr:
						switch (v) {
						case 0: case 1: case 2: case 3:
							// okay
							break;
						default:
							error(scale.expr, "A shifting scale using '%.*s' must be a constant integer or an immediate with the value 0, 1, 2, or 3, got %s", LIT(op.string), s);
							break;
						}
						break;
					default:
						error(op, "Unknown/unhandled scaling operator '%.*s'", LIT(op.string));
						break;
					}

					if (op.kind == Token_Shr) {
						if (asm_check_arch() != TargetArch_arm64) {
							error(op, "The target platform does not support '%.*s' for shifting scale parameters in memory operands", LIT(op.string));
						}
					}

					add_type_and_value(ctx, scale.expr, scale.mode, scale.type, scale.value);
				}
			} else {
				Entity *param_entity = entity_of_node(scale.expr);
				if (param_entity == nullptr || param_entity->kind != Entity_Variable) {
					gbString s = expr_to_string(scale.expr);
					error(scale.expr, "A scale must be a constant integer or an immediate, got %s", s);
					gb_string_free(s);
					break;
				}
				auto kind = check_asm_find_kind(param_entity, ate->decls);
				if (kind != AsmTemplateEntityDecl_Immediate) {
					gbString s = expr_to_string(scale.expr);
					error(scale.expr, "A scale must be a constant integer or an immediate, got %s", s);
					gb_string_free(s);
					break;
				}
			}
		}

		// displacement: an integer that fits a signed 32-bit value
		for (int i = 0; disp.expr && i == 0; i++) {
			if (disp.expr->kind == Ast_AsmRegister) {
				error(disp.expr, "A displacement must be a constant integer value, got a register");
				break;
			}

			if (disp.expr->kind == Ast_AsmLabelDecl) {
				// NOTE(bill): The label was resolved (and marked used) by the recursive operand check
				// above, so all that is left is rejecting the encodings that cannot carry it.
				if (!check_asm_target_supports_label_memory_operand()) {
					error(disp.expr, "The target platform does not support label references within memory operands");
					break;
				}
				if (base.expr != nullptr || index.expr != nullptr || scale.expr != nullptr) {
					error(disp.expr, "A label reference within a memory operand cannot be combined with a base, index, or scale; it is always relative to the instruction pointer");
				}
				break;
			}

			// A displacement must be assemble-time constant. A register-valued
			// parameter belongs in the index slot, not the displacement.
			if (disp.mode == Addressing_Constant && disp.value.kind == ExactValue_Integer) {
				AsmMismatch m = AsmMismatch_None;
				i32 needed = 0;
				if (!check_asm_immediate_value_fits(disp.value, 32, &needed, &m)) {
					gbString vs = exact_value_to_string(disp.value);
					error(disp.expr, "A memory displacement must fit in a signed 32-bit value, got %s (needs %d bits)", vs, cast(int)needed);
					gb_string_free(vs);
				}
				break;
			}

			Entity *param_entity = entity_of_node(disp.expr);
			if (asm_entity_is_symbol(param_entity)) {
				break; // `[%gp + sym]`, checked with the operand's classification
			}
			if (param_entity != nullptr && param_entity->kind == Entity_Variable) {
				auto kind = check_asm_find_kind(param_entity, ate->decls);
				if (kind == AsmTemplateEntityDecl_Immediate) {
					// A $-immediate parameter is a legal (assemble-time) displacement.
					break;
				}
				if (kind == AsmTemplateEntityDecl_Register) {
					error(disp.expr, "A register parameter cannot be a displacement; use it as an index, e.g. [base + %.*s]", LIT(disp.expr->Ident.token.string));
					break;
				}
			}

			gbString s = expr_to_string(disp.expr);
			error(disp.expr, "A displacement must be a constant integer or immediate, got %s", s);
			gb_string_free(s);
		}

		if (index.expr != nullptr) {
			if (!asm_ctx->supports_memory_index_not_just_disp()) {
				error(index.expr, "The target platform does not support memory indexing within memory operands, only displacements");
			}
		}
		if (scale.expr != nullptr) {
			if (!asm_ctx->supports_memory_index_not_just_disp()) {
				error(scale.expr, "The target platform does not support memory index scaling within memory operands");
			}
		}

		if (mem_op->type) {
			Type *t = check_type(ctx, mem_op->type);
			if (t != nullptr && t != t_invalid) {
				if (is_valid_asm_parameter_type(t) && !is_type_internally_pointer_like(t)) {
					operand->type = alloc_type_pointer(t);
				} else {
					gbString s = type_to_string(t);
					error(mem_op->type, "Asm memory operands type interpretation must be either an integer, boolean, float, or #simd vector, got %s", s);
					gb_string_free(s);
					// leave operand->type == t_rawptr ("unsized")
				}
			}
		}

		return;
	case_end;
	case_ast_node(label, AsmLabelDecl, expr);
		ast_node(name, Ident, label->name);
		Entity *found = scope_lookup_current(label_scope, name->interned, name->hash);
		if (found == nullptr) {
			error(expr, "Undeclared asm label '.%.*s'", LIT(name->token.string));
			return;
		}
		add_entity_use(ctx, label->name, found);
		add_type_and_value(ctx, expr, Addressing_Value, found->type, {});
		return;
	case_end;

	case_ast_node(ie, IndexExpr, expr);
		if (!allow_memory_operands) {
			error(expr, "Invalid use of an index expression in an asm operand");
			return;
		}

		Operand lhs = {};
		Operand rhs = {};
		check_asm_instruction_operand(asm_ctx, ctx, entity, &lhs, ie->expr,  false);
		check_asm_instruction_operand(asm_ctx, ctx, entity, &rhs, ie->index, false);

		auto lhs_kind = determine_asm_operand_kind(&lhs);
		if (lhs_kind != AsmOperand_Register) {
			gbString s = expr_to_string(lhs.expr);
			error(lhs.expr, "Expected a vector register, got '%s' which is %.*s",
			      s, LIT(asm_operand_kind_expected_strings[lhs_kind]));
			gb_string_free(s);
		} else if (!is_type_simd_vector(lhs.type)) {
			gbString s = type_to_string(lhs.type);
			error(lhs.expr, "Expected a vector register, got %s", s);
			gb_string_free(s);
		}

		auto rhs_kind = determine_asm_operand_kind(&rhs);
		if (rhs_kind != AsmOperand_Immediate) {
			gbString s = expr_to_string(rhs.expr);
			error(rhs.expr, "Expected an integer immediate as an index, got '%s' which is %.*s",
			      s, LIT(asm_operand_kind_expected_strings[rhs_kind]));
			gb_string_free(s);
		} else if (!is_type_integer(rhs.type)) {
			gbString s = type_to_string(rhs.type);
			error(rhs.expr, "Expected an integer immediate as an index, got %s", s);
			gb_string_free(s);
		} else if (rhs.mode != Addressing_Constant || rhs.value.kind != ExactValue_Integer) {
			Entity *pe = entity_of_node(rhs.expr);
			bool is_poly_const = pe != nullptr && pe->kind == Entity_Variable &&
			                     (pe->flags & EntityFlag_PolyConst) != 0;
			if (!is_poly_const) {
				error(rhs.expr, "A vector lane index must be an assemble-time integer constant");
			}
		}

		if (asm_check_arch() != TargetArch_arm64) {
			error(expr, "The target platform does not support vector element extraction syntax");
		}

		operand->expr = expr;
		operand->mode = Addressing_Value;
		operand->type = base_array_type(lhs.type);
		operand->value = {};

		add_type_and_value(ctx, operand->expr, operand->mode, operand->type, operand->value);

		if (rhs.mode == Addressing_Constant) {
			add_type_and_value(ctx, rhs.expr, rhs.mode, rhs.type, rhs.value);
		}
		return;
	case_end;

	case_ast_node(be, BinaryExpr, expr);
		if (be->op.kind == Token_Add || be->op.kind == Token_Sub) {
			// `symbol ± offset`: a MIPS jump or address target the linker resolves with an addend
			if (ate->arch != AsmTemplateArch_Target || asm_check_arch() != TargetArch_mips32be) {
				error(be->op, "Only a MIPS template names 'symbol %.*s offset'", LIT(be->op.string));
				return;
			}
			Operand sym = {};
			Operand offset = {};
			check_asm_instruction_operand(asm_ctx, ctx, entity, &sym,    be->left,  false);
			check_asm_instruction_operand(asm_ctx, ctx, entity, &offset, be->right, false);
			if (sym.mode == Addressing_Invalid || offset.mode == Addressing_Invalid) {
				return;
			}
			if (be->left->kind != Ast_Ident || !asm_entity_is_symbol(entity_of_node(be->left))) {
				gbString str = expr_to_string(be->left);
				error(be->left, "The left side of '%.*s' in an asm operand must be a proc or global variable, got %s",
				      LIT(be->op.string), str);
				gb_string_free(str);
				return;
			}
			if (offset.mode != Addressing_Constant || offset.value.kind != ExactValue_Integer) {
				gbString str = expr_to_string(be->right);
				error(be->right, "The offset of a symbol in an asm operand must be a constant integer, got %s", str);
				gb_string_free(str);
				return;
			}
			i32 needed = 0;
			AsmMismatch mismatch = AsmMismatch_None;
			if (!check_asm_immediate_value_fits(offset.value, 32, &needed, &mismatch)) {
				gbString str = exact_value_to_string(offset.value);
				error(be->right, "The offset of a symbol in an asm operand must fit in a signed 32-bit value, got %s", str);
				gb_string_free(str);
				return;
			}
			operand->expr = expr;
			operand->mode = Addressing_Value;
			operand->type = sym.type;
			return;
		}
		switch (be->op.kind) {
		case Token_Shl:
		case Token_Shr:
		case Token_Mul:
			break;
		default:
			error(be->op, "Unsupported operator '%.*s' in an asm operand; only a register shift/scale ('<<', '>>', '*') is allowed here", LIT(be->op.string));
			return;
		}

		if (asm_check_arch() != TargetArch_arm64) {
			error(expr, "Asm shifted/scaled register operands are not supported by the target platform");
			return;
		}

		Operand reg    = {};
		Operand amount = {};
		check_asm_instruction_operand(asm_ctx, ctx, entity, &reg,    be->left,  false);
		check_asm_instruction_operand(asm_ctx, ctx, entity, &amount, be->right, false);
		if (reg.mode == Addressing_Invalid || amount.mode == Addressing_Invalid) {
			return;
		}
		if (determine_asm_operand_kind(&reg) != AsmOperand_Register) {
			gbString s = expr_to_string(reg.expr);
			error(reg.expr, "The left-hand side of a register shift/scale must be a register, got %s", s);
			gb_string_free(s);
			return;
		}

		if (determine_asm_operand_kind(&amount) != AsmOperand_Immediate) {
			error(amount.expr, "The right side of a register shift/scale must be an immediate");
			return;
		}

		if (amount.mode == Addressing_Constant && amount.value.kind == ExactValue_Integer) {
			i64 amt = exact_value_to_i64(amount.value);
			if (be->op.kind == Token_Mul) {
				if (amt <= 0 || (amt & (amt-1)) != 0) {
					error(be->right, "A register scale using '*' must be a positive power of two, got %lld", cast(long long)amt);
					return;
				}
			} else {
				i64 max_shift = 63;
				if (reg.type != nullptr && is_type_integer(reg.type)) {
					max_shift = 8*cast(i64)type_size_of(reg.type) - 1;
				}
				if (amt < 0 || amt > max_shift) {
					error(be->right, "A register shift amount must be within 0..=%lld, got %lld", cast(long long)max_shift, cast(long long)amt);
					return;
				}
			}
		}

		operand->mode = reg.mode;
		operand->type = reg.type;
		return;
	case_end;
	}

	{
		gbString s = expr_to_string(expr);
		error(expr, "Invalid asm operand, got %s", s);
		gb_string_free(s);
	}
	return;
}


// `@(rsp)` marks RSP Microcode (asm_tables_rsp.cpp). The collector already read it to
// set Entity.AsmTemplate.arch; here it only has to be accepted. `@(rsp, rsp_origin = A)`
// makes the template a whole Microcode whose first instruction is at address A, as
// libdragon's rsp.ld places .text at 0xA4001000.
gb_internal DECL_ATTRIBUTE_PROC(asm_template_decl_attribute) {
	if (name == "rsp") {
		if (value != nullptr) {
			error(value, "Expected no value for '%.*s'", LIT(name));
		}
		return true;
	}
	if (name == "rsp_origin") {
		ExactValue ev = check_decl_attribute_value(c, value);
		if (ev.kind == ExactValue_Integer) {
			bool in_range = compare_exact_values(Token_GtEq, ev, exact_value_i64(0)) &&
			                compare_exact_values(Token_LtEq, ev, exact_value_i64(0xFFFFFFFC));
			i64 origin = in_range ? exact_value_to_i64(ev) : 0;
			if (!in_range || (origin & 3) != 0) {
				error(value, "'rsp_origin' is a 32-bit address of a word, a multiple of 4");
			} else {
				ac->rsp_origin_elem = elem;
				ac->rsp_origin = origin;
			}
		} else {
			error(elem, "Expected a constant integer address for '%.*s'", LIT(name));
		}
		return true;
	}
	return proc_decl_attribute(c, elem, name, value, ac);
}

// NOTE(bill): the signature is everything needed to call an asm template, the rest is checked by `check_asm_template_body`
gb_internal bool check_asm_template_signature(CheckerContext *ctx, Entity *entity, DeclInfo *d) {
	GB_ASSERT(entity->kind == Entity_AsmTemplate);
	auto *ate = &entity->AsmTemplate;

	String asm_template_name = entity->token.string;
	gb_unused(asm_template_name);

	ast_node(at, AsmTemplate, d->init_expr);

	GB_ASSERT(at->signature != nullptr);
	if (at->signature->kind != Ast_ProcType) {
		error(at->signature, "Expected a valid signature, got %.*s", LIT(ast_strings[at->signature->kind]));
		entity->type = t_invalid;
		return false;
	}
	AstProcType *pt = &at->signature->ProcType;

	ate->param_scope = create_scope(ctx->info, ctx->scope);
	ate->label_scope = create_scope(ctx->info, ctx->scope);

	ate->decls.allocator = heap_allocator();

	Type *params  = check_asm_template_signature_params(ctx, ate->param_scope, pt->params,  true,  &ate->decls);
	Type *results = check_asm_template_signature_params(ctx, ate->param_scope, pt->results, false, &ate->decls);

	Type *type = alloc_type_proc(ate->param_scope, params, params->Tuple.variables.count, results, results->Tuple.variables.count, false, pt->calling_convention);
	type->Proc.diverging = pt->diverging;
	if (!type->Proc.diverging && results->Tuple.variables.count != 0) {
		// always require the results of `asm` templates
		type->Proc.require_results = true;
	}
	entity->type   = type;
	ate->proc_type = type;

	AttributeContext ac = make_attribute_context({}, {});
	if (d != nullptr) {
		check_decl_attributes(ctx, d->attributes, asm_template_decl_attribute, &ac);
	}
	if (ac.rsp_origin_elem != nullptr) {
		if (ate->arch != AsmTemplateArch_Rsp) {
			error(ac.rsp_origin_elem, "'rsp_origin' places whole RSP Microcode; it needs @(rsp)");
		} else {
			ate->is_whole_microcode = true;
			ate->rsp_origin = ac.rsp_origin;
		}
	}
	check_target_feature_attributes(ac, entity, type);
	return true;
}

// NOTE(bill): the specification block, the clobbers, and the instructions
template <typename AsmCtx>
gb_internal void check_asm_template_body(AsmCtx *asm_ctx, CheckerContext *ctx, Entity *entity, DeclInfo *d) {
	GB_ASSERT(entity->kind == Entity_AsmTemplate);
	auto *ate = &entity->AsmTemplate;

	ast_node(at, AsmTemplate, d->init_expr);

	Type *type = ate->proc_type;
	GB_ASSERT(type != nullptr && type->kind == Type_Proc);

	check_asm_specs(asm_ctx, ctx, ate->param_scope, at->specs, &ate->decls);

	if (char const *why = asm_hook_unpinned_parameter_reason(asm_ctx, 0)) {
		for (auto const &ed : ate->decls) {
			if (ed.entity == nullptr || ed.pin.len != 0 || ed.tie >= 0) {
				continue;
			}
			bool tied_to = false; // the output of a tie shares its input's register
			for (auto const &other : ate->decls) {
				if (other.tied_entity == ed.entity || (other.tie >= 0 && other.tie < ate->decls.count && ate->decls[other.tie].entity == ed.entity)) {
					tied_to = true;
				}
			}
			if (!tied_to) {
				error(ed.entity->token, "'asm' parameter '%.*s' is not pinned to a register: %s",
				      LIT(ed.entity->token.string), why);
			}
		}
	}

	bool is_pure_annotated = false;
	{ // check clobbers
		bool is_volatile       = false;
		bool is_align_stack    = false;
		auto *clobber_registers_set  = &entity->AsmTemplate.clobber_registers_set;
		auto *preserve_registers_set = &entity->AsmTemplate.preserve_registers_set;

		bool clobber_flags  = false;
		bool clobber_memory = false;

		for (Ast *clobber_ : at->clobbers) {
			ast_node(clobber, AsmClobber, clobber_);

			if (clobber->value == nullptr) {
				if (clobber->name.string == "volatile") {
					if (is_volatile) {
						error(clobber->name, "#volatile has already been defined as an asm specification");
					}
					is_volatile = true;
				} else if (clobber->name.string == "align_stack") {
					if (is_align_stack) {
						error(clobber->name, "#align_stack has already been defined as an asm specification");
					}
					is_align_stack = true;
				} else if (clobber->name.string == "pure") {
					if (is_pure_annotated) {
						error(clobber->name, "#pure has already been defined as an asm specification");
					}
					is_pure_annotated = true;
				} else if (clobber->name.string == "noreorder") {
					if (entity->AsmTemplate.is_noreorder) {
						error(clobber->name, "#noreorder has already been defined as an asm specification");
					} else if (entity->AsmTemplate.arch == AsmTemplateArch_Rsp) {
						error(clobber->name, "#noreorder is redundant on an @(rsp) template: its delay slots are always explicit");
					} else if (asm_check_arch() != TargetArch_mips32be) {
						error(clobber->name, "#noreorder is only valid on MIPS CPU templates (-target:n64 or -target:freestanding_mips32be)");
					} else {
						entity->AsmTemplate.is_noreorder = true;
					}
				} else {
					error(clobber->name, "Unknown clobber directive '#%.*s'", LIT(clobber->name.string));
				}
				continue;
			}

			if (clobber->name.string == "preserve" ||
			    clobber->name.string == "clobber") {
				// okay
			} else {
				error(clobber->name, "Unknown clobber directive '#%.*s'", LIT(clobber->name.string));
				continue;
			}

			bool is_preserve = clobber->name.string == "preserve";
			auto *target_set = is_preserve ? preserve_registers_set : clobber_registers_set;

			switch (clobber->value->kind) {
			case_ast_node(asm_reg, AsmRegister, clobber->value)
				String reg = asm_reg->name.string;

				if (reg == "flags") {
					// `%flags` clobbers all condition flags — the preferred spelling.
					// A specific flag bit (`%flags.z`) can't be individually clobbered,
					// and flags are meaningless for `#preserve`.
					if (asm_reg->flag.string != "") {
						error(asm_reg->flag, "#%.*s on a specific flag ('%%flags.%.*s') is not allowed; use '%%flags' to clobber all condition flags",
						      LIT(clobber->name.string), LIT(asm_reg->flag.string));
					} else if (is_preserve) {
						error(clobber->value, "Expected a register for a '#preserve' specification, got '%%flags'");
					} else if (clobber_flags) {
						error(clobber->value, "#clobber %%flags has already been defined");
					} else {
						clobber_flags = true;
					}
				} else {
					if (asm_reg->flag.string != "") {
						error(asm_reg->flag, "#%.*s on specific flags is not allowed", LIT(clobber->name.string));
					}
					Operand operand = {};
					if (check_register(asm_ctx, &operand, asm_reg)) {
						if (string_set_update(target_set, reg)) {
							error(clobber->value, "#%.*s %%%.*s has already been defined", LIT(clobber->name.string), LIT(reg));
						}
					}
				}
			case_end;
			case_ast_node(ident, Ident, clobber->value);
				String str = ident->token.string;
				if (is_preserve) {
					// #preserve applies only to registers, not flags/memory.
					error(clobber->value, "Expected a register for a '#preserve' specification, got '%.*s'", LIT(str));
				} else if (str == "flags") {
					// Deprecated bare-identifier spelling; `%flags` is the register form.
					warning(clobber->value, "#clobber flags is deprecated; use '#clobber %%flags' instead");
					if (clobber_flags) {
						error(clobber->value, "#clobber flags has already been defined");
					}
					clobber_flags = true;
				} else if (str == "memory") {
					if (clobber_memory) {
						error(clobber->value, "#clobber memory has already been defined");
					}
					clobber_memory = true;
				} else {
					error(clobber->value, "Expected either a register, 'flags', or 'memory' for a '#%.*s' specification, got '%.*s'", LIT(str), LIT(clobber->name.string));
				}
			case_end;
			default:
				error(clobber->value, "Expected a register%s for a '#%.*s' specification",
				      is_preserve ? "" : ", 'flags', or 'memory'",
				      LIT(clobber->name.string));
				break;
			}
		}

		entity->AsmTemplate.clobber_flags  = clobber_flags;
		entity->AsmTemplate.clobber_memory = clobber_memory;
		entity->AsmTemplate.is_volatile    = is_volatile;
		entity->AsmTemplate.is_align_stack = is_align_stack;

		// add normalizations for the registers too
		for (String const &reg : *clobber_registers_set) {
			u16 bit = asm_ctx->clobber_bit_for_reg_name(reg);
			if (bit == 0) {
				// A register outside the table's tracked set (e.g. riscv64 %t0) has no
				// canonical alias to add. clobber_reg_bit_name(0) is the placeholder "<reg>",
				// which would otherwise reach the LLVM constraint string as ~{<reg>}.
				continue;
			}
			String rname = make_string_c(asm_ctx->clobber_reg_bit_name(bit));
			if (rname != reg) {
				string_set_update(clobber_registers_set, rname);
			}
		}

		for (String const &reg : *preserve_registers_set) {
			u16 bit = asm_ctx->clobber_bit_for_reg_name(reg);
			if (bit == 0) {
				continue; // untracked register: keep its own name, as above
			}
			String rname = make_string_c(asm_ctx->clobber_reg_bit_name(bit));
			if (rname != reg) {
				string_set_update(preserve_registers_set, rname);
			}
		}
	}


	// Two distinct operands pinned to the same physical register only makes sense when
	// they are tied (they intentionally share one register). Compared by bit so %eax
	// and %rax collide. Flag pins ("flags") yield bit 0 and are skipped.
	for_array(i, ate->decls) {
		auto const &a = ate->decls[i];
		if (a.pin.len == 0) {
			continue;
		}
		u16 abit = asm_ctx->clobber_bit_for_reg_name(a.pin);
		if (abit == 0) {
			continue;
		}
		for (isize j = i+1; j < ate->decls.count; j++) {
			auto const &b = ate->decls[j];
			if (b.pin.len == 0 || asm_ctx->clobber_bit_for_reg_name(b.pin) != abit) {
				continue;
			}
			bool tied = (a.tie == cast(i32)j) || (b.tie == cast(i32)i);
			if (tied) {
				continue;
			}
			error(b.entity ? b.entity->token : entity->token,
			      "Parameters '%.*s' and '%.*s' are both pinned to %%%s but are not tied",
			      LIT(a.entity->token.string), LIT(b.entity->token.string),
			      asm_ctx->clobber_reg_bit_name(abit));
		}
	}

	// NOTE(bill): LLVM does not allow a clobber of a register that is also an output
	for (auto const &ed : ate->decls) {
		if (ed.param_group != AsmTemplateEntityDeclParamGroup_Output || ed.pin.len == 0) {
			continue;
		}
		u16 bit = asm_ctx->clobber_bit_for_reg_name(ed.pin);
		if (bit == 0) {
			continue;
		}
		String rname = make_string_c(asm_ctx->clobber_reg_bit_name(bit));
		if (string_set_exists(&ate->clobber_registers_set, rname)) {
			error(ed.entity->token,
			      "'asm' output '%.*s' is pinned to %%%.*s, which '#clobber' also names; an output's register is already written, so remove the '#clobber'",
			      LIT(ed.entity->token.string), LIT(ed.pin));
		}
	}

	// collect label decls
	for (Ast *instruction_ : at->instructions) {
		switch (instruction_->kind) {
		case_ast_node(label, AsmLabelDecl, instruction_);
			GB_ASSERT(label->name->kind == Ast_Ident);
			Ast *name = label->name;
			if (is_blank_ident(name)) {
				error(name, "Asm label definition cannot be '_'");
				continue;
			}
			Entity *label_entity = alloc_entity_label(ate->label_scope, name->Ident.token, nullptr, instruction_, nullptr);
			Entity *found = scope_insert(ate->label_scope, label_entity);
			if (found != nullptr) {
				TokenPos pos = found->token.pos;
				error(name,
				      "Redeclaration of the label '%.*s' in this scope\n"
				      "\tat %s",
				      LIT(name->Ident.token.string), token_pos_to_string(pos));
				continue;
			}
			name->Ident.entity = label_entity;
		case_end;
		}
	}

	// NOTE(bill, 2026-08-24): Construct a control-flow graph (CFG) from the instructions
	// to do further analysis which is not possible with an conservative straight-line approximation
	// Using a CFG is a much sounder approach for calculating:
	// * read-before-writes
	//   * sub-register width checks
	//   * `%flags` checks
	// * divergence
	// * unreachable code
	// * liveness checks (forward and backwards)

	// NOTE(bill): the AsmCfg structure also hold information which is used to in the linear pass
	// mainly because it will be used later on by it, so it makes sense to keep them together as
	// one unit rather than two separate structures.

	AsmCfg cfg = {};
	asm_cfg_init(&cfg);
	defer (asm_cfg_destroy(&cfg));

	// Snapshot the declared #clobber/#preserve registers for the literal-write check,
	// before the instructions fold their implicit clobbers into the same set.
	for (String const &reg : ate->clobber_registers_set) {
		auto r = asm_ctx->register_lookup(reg);
		if (r) {
			array_add(&cfg.declared_write_reg_codes, cast(AsmRegCode)asm_register_code(asm_ctx, r));
		}
	}
	for (String const &reg : ate->preserve_registers_set) {
		auto r = asm_ctx->register_lookup(reg);
		if (r) {
			array_add(&cfg.declared_write_reg_codes, cast(AsmRegCode)asm_register_code(asm_ctx, r));
		}
	}

	Array<Operand> operands = {};
	operands.allocator = heap_allocator();
	array_reserve(&operands, 16);
	defer (array_free(&operands));

	// %at is nameable in a #noreorder body only (asm_hook_literal_register_reject_reason_in_body).
	AsmCheckNoreorderBodyScope noreorder_body_scope(ate->is_noreorder);

	u8 previous_prefix = 0;
	Ast *previous_prefix_instr = nullptr; // for a good error location
	bool all_instructions_good = true;

	for (Ast *instruction_ : at->instructions) {
		switch (instruction_->kind) {
		case_ast_node(instr, AsmInstruction, instruction_);
			GB_ASSERT(instr->name->kind == Ast_Ident);

			u16 mnemonic     = 0;
			u8  suffix_flags = 0;
			CheckMnemomicResult res = check_mnemonic_name(asm_ctx, instr, &mnemonic, &suffix_flags);

			array_clear(&operands);
			for (Ast *expr : instr->operands) {
				Operand operand = {};
				check_asm_instruction_operand(asm_ctx, ctx, entity, &operand, expr, /*allow_memory_operands*/true);
				array_add(&operands, operand);
			}

			bool operands_checked = true;
			for (Operand const &o : operands) {
				operands_checked &= !check_asm_operand_failed(o);
			}
			if (!operands_checked && res != CheckMnemomic_Prefix && res != CheckMnemomic_Invalid) {
				// Already reported against the operand itself.
				all_instructions_good = false;
				cfg.saw_any_instructions = true;
				previous_prefix = 0;
				previous_prefix_instr = nullptr;
			} else if (res == CheckMnemomic_Prefix) {
				if (instr->operands.count != 0) {
					error(instr->name, "A prefix must not have any operands, and be separate from the instruction it is prefixing");
				}
				if (previous_prefix != 0) {
					error(instr->name, "A prefix cannot immediately follow another prefix");
				}
				previous_prefix = cast(u8)mnemonic;
				previous_prefix_instr = instruction_;
			} else if (res == CheckMnemomic_Mnemonic) {
				instr->suffix_flags = suffix_flags;
				all_instructions_good &= check_mnemonic(asm_ctx, ctx, entity, instr, mnemonic, 0, slice_from_array(operands),
				                                        previous_prefix, previous_prefix_instr,
				                                        &cfg);

				cfg.saw_any_instructions = true;

				previous_prefix = 0;
				previous_prefix_instr = nullptr;
			} else if (res == CheckMnemomic_PseudoMnemonic) {
				instr->suffix_flags = suffix_flags;

				u16 pseudo_mnemonic = cast(u16)mnemonic;
				auto alias = asm_ctx->pseudo_alias(cast(u16)pseudo_mnemonic);
				u16 target_mnemonic = cast(u16)alias.target;
				all_instructions_good &=check_mnemonic(asm_ctx, ctx, entity, instr, target_mnemonic, pseudo_mnemonic, slice_from_array(operands),
				                                       previous_prefix, previous_prefix_instr,
				                                       &cfg);

				cfg.saw_any_instructions = true;

				previous_prefix = 0;
				previous_prefix_instr = nullptr;
			} else if (res == CheckMnemomic_PseudoMacroMnemonic) {
				instr->suffix_flags = suffix_flags;
				all_instructions_good &= check_pseudo_macro_mnemonic(asm_ctx, entity, instr, slice_from_array(operands));

				cfg.saw_any_instructions = true;

				previous_prefix = 0;
				previous_prefix_instr = nullptr;
			} else {
				// invalid mnemonic already reported; a pending prefix now has no target
				all_instructions_good = false;
				previous_prefix = 0;
				previous_prefix_instr = nullptr;
			}
		case_end;

		case_ast_node(label, AsmLabelDecl, instruction_);
			if (previous_prefix != 0) {
				error(previous_prefix_instr, "A prefix must be immediately followed by an instruction, but a label declaration was found");
				previous_prefix = 0;
				previous_prefix_instr = nullptr;
			}
		case_end;

		case_ast_node(dir, AsmDirective, instruction_);
			String name = dir->name.string;
			if (name == "byte") {
				if (dir->operands.count == 0) {
					error(dir->name, "Expected 1 or more integers for the asm directive #%.*s", LIT(name));
					break;
				}
				array_clear(&operands);
				for (Ast *expr : dir->operands) {
					Operand operand = {};
					check_asm_instruction_operand(asm_ctx, ctx, entity, &operand, expr, /*allow_memory_operands*/true);
					array_add(&operands, operand);
				}
				for (auto &op : operands) {
					if (op.mode != Addressing_Constant) {
						error(op.expr, "Expected an integer for the asm directive #%.*s", LIT(name));
						continue;
					}
					check_assignment(ctx, &op, t_u8, str_lit("asm '#byte' directive"));
				}
			} else if (name == "align") {
				if (dir->operands.count != 1) {
					error(dir->name, "Expected 1 integer for the asm directive #%.*s", LIT(name));
					break;
				}
				array_clear(&operands);
				for (Ast *expr : dir->operands) {
					Operand operand = {};
					check_asm_instruction_operand(asm_ctx, ctx, entity, &operand, expr, /*allow_memory_operands*/true);
					array_add(&operands, operand);
				}
				for (auto const &op : operands) {
					if (op.mode != Addressing_Constant) {
						error(op.expr, "Expected a power-of-two integer for the asm directive #%.*s", LIT(name));
						continue;
					}
					ExactValue ev = exact_value_to_integer(op.value);
					if (ev.kind != ExactValue_Integer) {
						error(op.expr, "Expected a power-of-two integer for the asm directive #%.*s", LIT(name));
						continue;
					}
					i64 i = exact_value_to_i64(ev);
					if (i < 0 || !is_power_of_two(i)) {
						error(op.expr, "Expected a power-of-two integer for the asm directive #%.*s, got %lld", LIT(name), cast(long long)i);
						continue;
					}
				}

			} else if (name == "skip" ||
			           name == "nop") {
				if (dir->operands.count != 1) {
					error(dir->name, "Expected 1 integer for the asm directive #%.*s", LIT(name));
					break;
				}
				array_clear(&operands);
				for (Ast *expr : dir->operands) {
					Operand operand = {};
					check_asm_instruction_operand(asm_ctx, ctx, entity, &operand, expr, /*allow_memory_operands*/true);
					array_add(&operands, operand);
				}
				for (auto const &op : operands) {
					if (op.mode != Addressing_Constant) {
						error(op.expr, "Expected an integer >0 for the asm directive #%.*s", LIT(name));
						continue;
					}
					ExactValue ev = exact_value_to_integer(op.value);
					if (ev.kind != ExactValue_Integer) {
						error(op.expr, "Expected an integer >0 for the asm directive #%.*s", LIT(name));
						continue;
					}
					i64 i = exact_value_to_i64(ev);
					if (i < 0) {
						error(op.expr, "Expected an integer >0 for the asm directive #%.*s, got %lld", LIT(name), cast(long long)i);
						continue;
					}
				}
			} else {
				error(dir->name, "Unknown asm directive: #%.*s", LIT(name));
			}

		case_end;

		case Ast_AsmUnroll: // an @(rsp) template's are expanded before its check (check_asm_rsp.cpp)
			error(instruction_, "'#unroll for' in an asm template body is supported only in @(rsp) templates");
			all_instructions_good = false;
			break;

		default:
			error(instruction_, "Unexpected instruction in asm template");
			break;
		}
	}
	if (previous_prefix != 0) {
		error(previous_prefix_instr, "A prefix must be immediately followed by an instruction, but the template ended");
	}


	for (auto const &ed : ate->decls) {
		if (is_type_simd_vector(ed.entity->type)) {
			i32 vw = cast(i32)(type_size_of(ed.entity->type) * 8);
			String feat = asm_ctx->required_vector_feature(vw);
			if (feat.len != 0 && !check_asm_template_feature_is_enabled(entity, feat)) {
				error(ed.entity->token,
				      "'asm' vector operand '%.*s' is %d-bit, which requires the '%.*s' target feature",
				      LIT(ed.entity->token.string), vw, LIT(feat));
			}
		}

		if (ed.param_group == AsmTemplateEntityDeclParamGroup_Output) {
			if (ed.tie >= 0 || ed.no_init) {
				// ignore
			} else if (ed.pin.len != 0) {
				auto r = asm_ctx->register_lookup(ed.pin);
				if (r && asm_hook_pin_reject_reason(asm_ctx, r, 0) != nullptr) {
					// already reported where the pin was declared
				} else if (asm_ctx->reg_is_non_allocateable(r)) {
					if (asm_check_arch() == TargetArch_amd64) {
						error(ed.entity->token,
						      "'asm' output '%.*s' is pinned to a register '%%%.*s' which cannot be an output; "
						      "read it into a general-purpose register in the body instead "
						      "(e.g. on AMD64, 'mov %%rax, %%%.*s' with the output pinned to %%rax)",
						      LIT(ed.entity->token.string), LIT(ed.pin), LIT(ed.pin));
					} else {
						error(ed.entity->token,
						      "'asm' output '%.*s' is pinned to a register '%%%.*s' which cannot be an output; "
						      "copy it into the output in the body instead",
						      LIT(ed.entity->token.string), LIT(ed.pin));
					}
				}
			}
		}
	}

	// NOTE(bill): After the linear collection pass of the mnemonics,
	// now do the CFG building, analysis, and liveness checks (only if everything was correct)

	cfg.has_unchecked_instructions = !all_instructions_good;
	check_asm_cfg_build(asm_ctx, &cfg, d->init_expr, entity);
	check_asm_cfg_analyse(asm_ctx, &cfg, ctx, entity);
	check_asm_cfg_liveness(asm_ctx, &cfg, entity, /*emit_dead_writes*/all_instructions_good);


	bool vet_unused = false;
	{
		AstFile *file = ctx->file;
		if (file == nullptr) {
			file = entity->file;
		}

		vet_unused = (ast_file_vet_flags(file) & VetFlag_UnusedVariables) != 0;
	}

	// Whole RSP Microcode's labels are entry points too, which data such as rspq's command
	// table names (intrinsics.rsp_template_label_offset).
	if (vet_unused && !ate->is_whole_microcode) {
		for (auto const &entry : ate->label_scope->elements) {
			Entity *le = entry.value;
			GB_ASSERT(le != nullptr);
			if ((le->flags & EntityFlag_Used) == 0) {
				error(le->token, "'asm' label '.%.*s' is declared but never referenced by any instruction", LIT(le->token.string));
			}
		}
	}

	if (vet_unused) {
		PtrSet<Entity *> refs = {};
		ptr_set_init(&refs);
		defer (ptr_set_destroy(&refs));
		u16 touched_regs = 0;
		auto touched_codes = array_make<AsmTableRegCode<AsmCtx>>(heap_allocator());
		defer (array_free(&touched_codes));

		for (Ast *instruction_ : at->instructions) {
			if (instruction_->kind == Ast_AsmInstruction) {
				for (Ast *op : instruction_->AsmInstruction.operands) {
					check_asm_collect_refs(asm_ctx, &refs, op, &touched_regs, &touched_codes);
				}
				// A tracked register the matched form reads implicitly (mflo reads %lo,
				// mfhi reads %hi) is a read of whatever is pinned to it.
				AsmInstructionFacts *facts = instruction_->AsmInstruction.facts;
				if (facts != nullptr) {
					touched_regs |= facts->read_regs;
				}
				// NOTE(bill): An implicit read (e.g. CQO reads RAX, CPUID reads EAX/ECX) uses the pinned register too
				if (AsmInstructionFacts *facts = instruction_->AsmInstruction.facts) {
					touched_regs |= facts->read_regs;
				}
			} else if (instruction_->kind == Ast_AsmDirective) {
				for (Ast *op : instruction_->AsmDirective.operands) {
					check_asm_collect_refs(asm_ctx, &refs, op, &touched_regs, &touched_codes);
				}
			}
		}

		for (auto const &ed : ate->decls) {
			bool is_scratch   = ed.param_group == AsmTemplateEntityDeclParamGroup_Scratch && ed.view_of < 0;
			bool is_immediate = ed.kind        == AsmTemplateEntityDecl_Immediate;
			bool is_input     = ed.param_group == AsmTemplateEntityDeclParamGroup_Input;
			if ((!is_scratch && !is_immediate && !is_input) || ed.entity == nullptr) {
				continue;
			}
			// Used if its identifier is referenced OR (for a pinned input or scratch) its
			// pinned register is named or implicitly read in the body. Immediates are never
			// register-touched, so they fall through to the entity check as before.
			if (ptr_set_exists(&refs, ed.entity)) {
				continue;
			}
			if (ed.pin.len != 0) {
				u16 pin_bit = asm_ctx->clobber_bit_for_reg_name(ed.pin);
				if (pin_bit != 0 && (touched_regs & pin_bit) != 0) {
					continue;
				}
				auto pr = asm_ctx->register_lookup(ed.pin);
				if (pin_bit == 0 && pr) {
					// An untracked pin has no bit; match it by register code instead.
					bool touched = false;
					for (auto code : touched_codes) {
						touched |= code == asm_register_code(asm_ctx, pr);
					}
					if (touched) {
						continue;
					}
				}
			}
			if (ed.tie >= 0) {
				// TODO(bill): Handle this edge case?
				continue;
			}

			char const *what = is_immediate ? "immediate" :
			                   is_input     ? "input" :
			                                  "scratch";
			error(ed.entity->token, "'asm' %s parameter '%.*s' is declared but never used", what, LIT(ed.entity->token.string));
		}
	}

	GB_ASSERT(entity->kind == Entity_AsmTemplate);
	if (type->Proc.result_count == 0 && !entity->AsmTemplate.is_volatile &&
	    !entity->AsmTemplate.clobber_memory &&
	    entity->AsmTemplate.has_observable_side_effect) {
		warning(entity->token,
		        "This asm template has an observable effect but declares no outputs "
		        "and does not #volatile in the specification block; it may be optimized away. "
		        "Please add #volatile if the effect is intended.");
	}

	if (entity->AsmTemplate.is_align_stack && !cfg.saw_call_or_mem) {
		warning(entity->token,
		        "#align_stack is redundant; this template makes no call and touches no memory "
		        "that would require the stack to be realigned");
	}

	{
		bool declared_effects = entity->AsmTemplate.is_volatile ||
		                        entity->AsmTemplate.clobber_memory ||
		                        entity->AsmTemplate.has_observable_side_effect;
		bool is_pure = cfg.can_be_pure && !declared_effects && !type->Proc.diverging;
		entity->AsmTemplate.is_pure = is_pure;

		if (is_pure_annotated && !is_pure) {
			Ast *node = cfg.impure_reason_node;
			char const *why = cfg.impure_reason;
			if (why == nullptr) {
				if (type->Proc.diverging) {
					why = "it is declared diverging (-> !) and computes no outputs";
				} else if (entity->AsmTemplate.clobber_memory) {
					why = "it declares '#clobber memory'";
				} else if (entity->AsmTemplate.is_volatile) {
					why = "it is declared '#volatile'";
				} else {
					why = "it declares an observable effect";
				}
			}
			Token tok = node ? ast_token(node): entity->token;
			error(tok, "'asm' template is marked #pure but it is not pure: %s", why);
		}
	}

	// NOTE(bill): LLVM does not allow the asm to write an input's register unless that input is tied to an output.
	// A pinned input whose register is written is tied to a discarded output in that register instead of being clobbered.
	for (auto &ed : ate->decls) {
		if (ed.param_group != AsmTemplateEntityDeclParamGroup_Input ||
		    ed.kind        != AsmTemplateEntityDecl_Register        ||
		    ed.tie         >= 0                                     ||
		    ed.view_of     >= 0                                     ||
		    ed.pin.len     == 0) {
			continue;
		}
		u16 bit = asm_ctx->clobber_bit_for_reg_name(ed.pin);
		if (bit == 0) {
			continue;
		}

		TEMPORARY_ALLOCATOR_GUARD();
		auto names = array_make<String>(temporary_allocator());
		for (String const &reg : ate->clobber_registers_set) {
			if (asm_ctx->clobber_bit_for_reg_name(reg) == bit) {
				array_add(&names, reg);
			}
		}
		for (String const &reg : names) {
			string_set_remove(&ate->clobber_registers_set, reg);
		}
		ed.pin_overwritten = names.count != 0;
	}
}

gb_internal void check_rsp_template_body(CheckerContext *ctx, Entity *e, DeclInfo *d); // check_asm_rsp.cpp

gb_internal void check_asm_template_from_entity(CheckerContext *c, Entity *e, DeclInfo *d) {
	GB_ASSERT(e->decl_info == d);
	if (!check_asm_template_signature(c, e, d)) {
		return;
	}
	if (e->AsmTemplate.arch == AsmTemplateArch_Rsp) {
		check_asm_template_body_later(c, e); // checked for the RSP on every build target
		return;
	}
	switch (build_context.metrics.arch) {
	case TargetArch_amd64:
	case TargetArch_riscv64:
	case TargetArch_arm64:
	case TargetArch_mips32be:
		check_asm_template_body_later(c, e);
		break;
	default:
		error(e->token, "asm templates are currently only supported on -target:*_amd64, *_riscv64, *_arm64 or *_mips32be, or as @(rsp) Microcode");
		break;
	}
}

gb_internal void check_asm_template_body_from_entity(CheckerContext *c, Entity *e) {
	GB_ASSERT(e->kind == Entity_AsmTemplate);
	DeclInfo *d = e->decl_info;
	GB_ASSERT(d != nullptr);

	Entity *anonymous_entity = e->AsmTemplate.node->AsmTemplate.anonymous_entity;
	if (anonymous_entity != nullptr && anonymous_entity != e) {
		// NOTE(bill): the call it is in was checked again and only the entity it made last is used
		return;
	}

	CheckerContext ctx = *c;
	ctx.scope = d->scope;
	ctx.decl  = d;

	if (e->AsmTemplate.arch == AsmTemplateArch_Rsp) {
		check_rsp_template_body(&ctx, e, d); // check_asm_rsp.cpp
		return;
	}

	if (build_context.metrics.arch == TargetArch_amd64) {
		check_asm_template_body(&g_asm_amd64, &ctx, e, d);
	} else if (build_context.metrics.arch == TargetArch_riscv64) {
		check_asm_template_body(&g_asm_riscv, &ctx, e, d);
	} else if (build_context.metrics.arch == TargetArch_arm64) {
		check_asm_template_body(&g_asm_arm64, &ctx, e, d);
	} else if (build_context.metrics.arch == TargetArch_mips32be) {
		check_asm_template_body(&g_asm_mips, &ctx, e, d);
	} else {
		GB_PANIC("asm templates are not supported for this target");
	}

	add_deps_from_child_to_parent(d);
	e->flags |= EntityFlag_ProcBodyChecked;
}

#include "check_asm_rsp.cpp"
