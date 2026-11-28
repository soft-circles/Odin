// check_asm_rsp.cpp: @(rsp) templates' body check, intrinsics.rsp_template_code and
// intrinsics.rsp_template_location
//
//     rsp_template_code     :: proc(t: <an @(rsp) asm template>) -> []Rsp_Code_Line
//     rsp_template_location :: proc(t: <an @(rsp) asm template>) -> runtime.Source_Code_Location
//     Rsp_Code_Line         :: struct {word: u32, line: i32}
//
// An @(rsp) template's check (check_rsp_template_body) is the CPU tables' check against
// the RSP table (asm_tables_rsp.cpp), plus what only the RSP needs: no type whose size
// is the build target's, and no layout measure (size_of, align_of, offset_of) of one.
// When that check reports nothing, it encodes the template, so every @(rsp) template is
// fully checked by `odin check` whether or not anything takes its words, and keeps the
// words for the builtin.
//
// rsp_template_code returns those words, one per instruction, each with the line of
// the template instruction it came from, as a constant built like `#load(path, []T)`:
// the value is the elements' bytes in the target's byte order. Odin64's Microcode
// generator takes a body's words from it in the host build that runs the generator.
// rsp_template_location is the template's declaration, for the generator's errors.
//
// The template must be a declared `@(rsp)` template: an RSP template is never called,
// so these are the places it is used as a value.

gb_internal void check_queued_asm_template_body(Checker *c, Entity *e, UntypedExprInfoMap *untyped);
gb_internal void rsp_check_routine_calls(Entity *e);
gb_internal void rsp_check_whole_microcode_forms(Entity *e);

// Its constant, like #load's, is global data, not a temporary of the stack frame.
gb_internal bool is_rsp_template_code_call(Ast *call) {
	call = unparen_expr(call);
	if (call == nullptr || call->kind != Ast_CallExpr) {
		return false;
	}
	Ast *proc = unparen_expr(call->CallExpr.proc);
	Entity *b = entity_of_node(proc);
	return proc->tav.mode == Addressing_Builtin && b != nullptr && b->kind == Entity_Builtin &&
	       (b->Builtin.id == BuiltinProc_rsp_template_code || b->Builtin.id == BuiltinProc_rsp_template_pins);
}

struct RspCodeLine {
	u32 word;
	i32 line;
};

// What the checker knows of one @(rsp) template, guarded by rsp_template_body_mutex.
struct RspTemplateState {
	bool               in_progress; // its body check is running, further up this thread's stack
	bool               encoded;     // its check reported nothing, and `lines` holds its words
	Array<RspCodeLine> lines;
	StringMap<i32>     label_words; // whole Microcode: each label's instruction index, for rsp_template_label_offset
};

// Serialises @(rsp) templates' body checks between their queued checks and the
// builtins, so each runs once. Recursive: a template's operand may itself take another
// template's words.
gb_global RecursiveMutex                         rsp_template_body_mutex;
gb_global PtrMap<Entity *, RspTemplateState *>   rsp_template_states;
gb_global bool                                   rsp_template_states_init;

gb_internal RspTemplateState *rsp_template_state(Entity *e) {
	if (!rsp_template_states_init) {
		map_init(&rsp_template_states);
		rsp_template_states_init = true;
	}
	RspTemplateState **found = map_get(&rsp_template_states, e);
	if (found != nullptr) {
		return *found;
	}
	RspTemplateState *st = gb_alloc_item(permanent_allocator(), RspTemplateState);
	map_set(&rsp_template_states, e, st);
	return st;
}

// int, uint and uintptr (and distinct or enum types of them): integers whose size is
// the build target's. An @(rsp) template's registers are 32 bits on every target.
gb_internal bool rsp_is_target_sized_integer(Type *type) {
	Type *bt = base_type(type);
	if (bt != nullptr && bt->kind == Type_Enum) {
		bt = base_type(bt->Enum.base_type);
	}
	return bt != nullptr && bt->kind == Type_Basic && is_type_integer(bt) && bt->Basic.size < 0;
}

// The type inside `type` that makes its layout the build target's, or nullptr when its
// size, alignment and field offsets are the same for every target. That is a type of
// target size (int, uint, uintptr, pointers, string, any, typeid, slices, maps, procs),
// or one whose alignment is capped by the target's max_align (128-bit integers, #simd,
// matrix), found through fields, elements and backing types.
gb_internal Type *rsp_target_layout_culprit(Type *type) {
	Type *t = base_type(type);
	if (t == nullptr) {
		return nullptr;
	}
	switch (t->kind) {
	case Type_Basic:
		if (t->Basic.size < 0) {
			return type;
		}
		if (is_type_integer(t) && t->Basic.size > 8) {
			return type;
		}
		return nullptr;
	case Type_Pointer:
	case Type_MultiPointer:
	case Type_SoaPointer:
	case Type_Proc:
	case Type_Slice:
	case Type_DynamicArray:
	case Type_FixedCapacityDynamicArray:
	case Type_Map:
	case Type_SimdVector:
	case Type_Matrix:
		return type;
	case Type_Array:
		return rsp_target_layout_culprit(t->Array.elem);
	case Type_EnumeratedArray:
		return rsp_target_layout_culprit(t->EnumeratedArray.elem);
	case Type_Enum:
		return rsp_target_layout_culprit(t->Enum.base_type);
	case Type_BitSet:
		return t->BitSet.underlying != nullptr ? rsp_target_layout_culprit(t->BitSet.underlying) : nullptr;
	case Type_BitField:
		return rsp_target_layout_culprit(t->BitField.backing_type);
	case Type_Struct:
		for (Entity *f : t->Struct.fields) {
			if (Type *c = rsp_target_layout_culprit(f->type)) {
				return c;
			}
		}
		return nullptr;
	case Type_Union:
		for (Type *v : t->Union.variants) {
			if (Type *c = rsp_target_layout_culprit(v)) {
				return c;
			}
		}
		return nullptr;
	case Type_Tuple:
		for (Entity *v : t->Tuple.variables) {
			if (Type *c = rsp_target_layout_culprit(v->type)) {
				return c;
			}
		}
		return nullptr;
	}
	return nullptr;
}

// Every parameter, output and named scratch is a 32-bit RSP register (or a vector
// register), so a type whose size is the host's means something else in each build.
gb_internal void rsp_check_parameter_types(Entity *e) {
	for (auto const &ed : e->AsmTemplate.decls) {
		Entity *pe = ed.entity;
		if (pe == nullptr || pe->type == nullptr || is_type_internally_pointer_like(pe->type) ||
		    !rsp_is_target_sized_integer(pe->type)) {
			continue;
		}
		gbString s = type_to_string(pe->type);
		error(pe->token, "'%.*s' has type '%s', whose size is the build target's; an @(rsp) template's registers "
		                 "are 32 bits whatever the build targets, so use i32 or u32",
		      LIT(pe->token.string), s);
		gb_string_free(s);
	}
}

// The type a size_of, align_of, offset_of or offset_of_by_string call measures, or
// nullptr when `call` is none of them.
gb_internal Type *rsp_measured_type(Ast *call) {
	ast_node(ce, CallExpr, call);
	Entity *b = entity_of_node(unparen_expr(ce->proc));
	if (b == nullptr || b->kind != Entity_Builtin || ce->args.count == 0) {
		return nullptr;
	}
	switch (b->Builtin.id) {
	case BuiltinProc_size_of:
	case BuiltinProc_align_of:
	case BuiltinProc_offset_of_by_string:
		return type_of_expr(ce->args[0]);
	case BuiltinProc_offset_of: {
		if (ce->args.count >= 2) {
			return type_of_expr(ce->args[0]);
		}
		Ast *sel = unparen_expr(ce->args[0]);
		if (sel != nullptr && sel->kind == Ast_SelectorExpr) {
			Type *t = type_of_expr(sel->SelectorExpr.expr);
			if (t != nullptr && is_type_pointer(t)) {
				t = type_deref(t);
			}
			return t;
		}
		return type_of_expr(ce->args[0]);
	}
	}
	return nullptr;
}

// Reports each size_of, align_of or offset_of in `node` (and in the constants it
// names, through their declarations) that measures a type whose layout is the build
// target's: the value is the host's in a host build and the N64's in an n64 build, so
// the template's words would depend on which one encodes them.
gb_internal void rsp_check_layout_measures(Ast *node, Ast *report_at, PtrSet<Entity *> *visited) {
	node = unparen_expr(node);
	if (node == nullptr) {
		return;
	}
	switch (node->kind) {
	case Ast_Ident:
	case Ast_SelectorExpr: {
		if (node->kind == Ast_SelectorExpr) {
			rsp_check_layout_measures(node->SelectorExpr.expr, report_at, visited);
		}
		Entity *ce = entity_of_node(node);
		if (ce != nullptr && ce->kind == Entity_Constant && ce->decl_info != nullptr &&
		    ce->decl_info->init_expr != nullptr && !ptr_set_update(visited, ce)) {
			// a measure in a constant's declaration is reported where the template uses it
			rsp_check_layout_measures(ce->decl_info->init_expr, report_at != nullptr ? report_at : node, visited);
		}
		return;
	}
	case Ast_UnaryExpr:
		rsp_check_layout_measures(node->UnaryExpr.expr, report_at, visited);
		return;
	case Ast_BinaryExpr:
		rsp_check_layout_measures(node->BinaryExpr.left,  report_at, visited);
		rsp_check_layout_measures(node->BinaryExpr.right, report_at, visited);
		return;
	case Ast_TernaryIfExpr:
		rsp_check_layout_measures(node->TernaryIfExpr.cond, report_at, visited);
		rsp_check_layout_measures(node->TernaryIfExpr.x,    report_at, visited);
		rsp_check_layout_measures(node->TernaryIfExpr.y,    report_at, visited);
		return;
	case Ast_TernaryWhenExpr:
		rsp_check_layout_measures(node->TernaryWhenExpr.cond, report_at, visited);
		rsp_check_layout_measures(node->TernaryWhenExpr.x,    report_at, visited);
		rsp_check_layout_measures(node->TernaryWhenExpr.y,    report_at, visited);
		return;
	case Ast_TypeCast:
		rsp_check_layout_measures(node->TypeCast.expr, report_at, visited);
		return;
	case Ast_AutoCast:
		rsp_check_layout_measures(node->AutoCast.expr, report_at, visited);
		return;
	case Ast_IndexExpr:
		rsp_check_layout_measures(node->IndexExpr.expr,  report_at, visited);
		rsp_check_layout_measures(node->IndexExpr.index, report_at, visited);
		return;
	case Ast_AsmMemoryOperand:
		for (Ast *term : node->AsmMemoryOperand.terms) {
			rsp_check_layout_measures(term, report_at, visited);
		}
		return;
	case Ast_AsmMemoryTerm:
		rsp_check_layout_measures(node->AsmMemoryTerm.operand, report_at, visited);
		rsp_check_layout_measures(node->AsmMemoryTerm.scale,   report_at, visited);
		return;
	case Ast_CallExpr: {
		if (Type *measured = rsp_measured_type(node)) {
			if (Type *culprit = rsp_target_layout_culprit(measured)) {
				gbString call = expr_to_string(node);
				gbString m    = type_to_string(measured);
				gbString c    = type_to_string(culprit);
				Ast *at = report_at != nullptr ? report_at : node;
				if (are_types_identical(measured, culprit)) {
					error(at, "'%s' measures '%s', whose layout is the build target's, so the @(rsp) template's words "
					          "would differ between a host and an n64 build; measure a type of fixed-size fields "
					          "(i32 or u32 for a DMEM address)", call, m);
				} else {
					error(at, "'%s' measures '%s', whose layout is the build target's because it holds '%s', so the "
					          "@(rsp) template's words would differ between a host and an n64 build; measure a type of "
					          "fixed-size fields (i32 or u32 for a DMEM address)", call, m, c);
				}
				gb_string_free(c);
				gb_string_free(m);
				gb_string_free(call);
			}
			return;
		}
		rsp_check_layout_measures(node->CallExpr.proc, report_at, visited);
		for (Ast *arg : node->CallExpr.args) {
			rsp_check_layout_measures(arg, report_at, visited);
		}
		return;
	}
	case Ast_FieldValue:
		rsp_check_layout_measures(node->FieldValue.value, report_at, visited);
		return;
	}
}

gb_internal void rsp_check_template_layout_measures(Entity *e) {
	ast_node(at, AsmTemplate, e->AsmTemplate.node);
	PtrSet<Entity *> visited = {};
	ptr_set_init(&visited);
	defer (ptr_set_destroy(&visited));
	for (Ast *instruction : at->instructions) {
		if (instruction->kind != Ast_AsmInstruction) {
			continue;
		}
		for (Ast *operand : instruction->AsmInstruction.operands) {
			rsp_check_layout_measures(operand, nullptr, &visited);
		}
	}
}

// The register a GPR operand, memory base or vector operand names: a literal register,
// or a parameter through its pin. Returns false when there is none, reported.
gb_internal bool rsp_template_operand_register(Entity *tmpl, Ast *expr, u32 *number_, String *flag_) {
	expr = unparen_expr(expr);
	if (flag_) *flag_ = {};
	if (expr != nullptr && expr->kind == Ast_AsmRegister) {
		auto r = g_asm_rsp.register_lookup(expr->AsmRegister.name.string);
		if (r == Asm_rsp::REG_INVALID) {
			return false; // reported by the check
		}
		*number_ = g_asm_rsp.reg_number(r);
		if (flag_ && expr->AsmRegister.flag.kind == Token_Ident) {
			*flag_ = expr->AsmRegister.flag.string;
		}
		return true;
	}
	Entity *pe = entity_of_node(expr);
	if (pe != nullptr && pe->kind == Entity_Variable) {
		for (auto const &ed : tmpl->AsmTemplate.decls) {
			if (ed.entity != pe) {
				continue;
			}
			String pin = ed.pin;
			if (pin.len == 0 && ed.tie >= 0 && ed.tie < tmpl->AsmTemplate.decls.count) {
				pin = tmpl->AsmTemplate.decls[ed.tie].pin;
			}
			auto r = g_asm_rsp.register_lookup(pin);
			if (r == Asm_rsp::REG_INVALID) {
				return false; // an unpinned parameter, reported by the check
			}
			*number_ = g_asm_rsp.reg_number(r);
			return true;
		}
	}
	error(expr, "Expected a register or a pinned parameter in an @(rsp) template");
	return false;
}

gb_internal bool rsp_template_constant(Ast *expr, i64 *value_) {
	if (expr == nullptr || expr->tav.mode != Addressing_Constant) {
		return false;
	}
	ExactValue ev = exact_value_to_integer(expr->tav.value());
	if (ev.kind != ExactValue_Integer) {
		return false;
	}
	*value_ = exact_value_to_i64(ev);
	return true;
}

// Encodes the checked body of `e`. Returns false when it has errors, which the check
// has reported, or reports what the encoder itself rejects.
gb_internal bool rsp_template_encode(Entity *e, Array<RspCodeLine> *out, StringMap<i32> *label_words) {
	Ast *node = e->AsmTemplate.node;
	GB_ASSERT(node != nullptr && node->kind == Ast_AsmTemplate);
	ast_node(at, AsmTemplate, node);

	// Lay out the labels: each one is the index of the next instruction.
	PtrMap<Ast *, i32> label_index = {};
	map_init(&label_index);
	defer (map_destroy(&label_index));
	i32 count = 0;
	bool ok = true;
	for (Ast *instruction : at->instructions) {
		switch (instruction->kind) {
		case Ast_AsmInstruction:
			count += 1;
			break;
		case Ast_AsmLabelDecl:
			map_set(&label_index, instruction, count);
			if (label_words != nullptr) {
				string_map_set(label_words, instruction->AsmLabelDecl.name->Ident.token.string, count);
			}
			break;
		case Ast_AsmDirective:
			error(instruction, "Asm directives are not supported in an @(rsp) template");
			ok = false;
			break;
		}
	}
	if (!ok) {
		return false;
	}

	i32 pc = 0;
	for (Ast *instruction : at->instructions) {
		if (instruction->kind != Ast_AsmInstruction) {
			continue;
		}
		ast_node(instr, AsmInstruction, instruction);
		if (instr->mnemonic == 0) {
			return false; // the instruction matched no form: reported by the check
		}
		auto forms = g_asm_rsp.encoding_forms(instr->mnemonic);
		if (instr->valid_form_index < 0 || instr->valid_form_index >= forms.count) {
			return false;
		}
		auto const &form = forms[instr->valid_form_index];
		if (instr->operands.count != form.explicit_count()) {
			return false;
		}

		u32 word = form.bits;
		bool fits = true;
		for_array(i, instr->operands) {
			Ast *expr = instr->operands[i];
			int  slot = g_asm_rsp.form_explicit_slot(form, cast(int)i);
			GB_ASSERT(0 <= slot && slot < 4);
			auto type = form.ops[slot];
			auto enc  = form.enc[slot];

			u32 reg     = 0;
			u32 element = 0;
			i64 value   = 0;
			switch (type) {
			case Asm_rsp::OP_GPR:
				if (!rsp_template_operand_register(e, expr, &reg, nullptr)) {
					return false;
				}
				if (instr->mnemonic == Asm_rsp::M_JALR && reg == 31) {
					error(expr, "'jalr' jumps through %%ra and links into it, which is UNPREDICTABLE (rs = rd); "
					      "GNU as rejects 'jalr $31'");
					return false;
				}
				break;
			case Asm_rsp::OP_VR:
			case Asm_rsp::OP_VR_ELEM:
			case Asm_rsp::OP_VR_LS:
			case Asm_rsp::OP_VR_LS_LANE:
			case Asm_rsp::OP_VR_LS_EVEN:
			case Asm_rsp::OP_VR_BYTE:
			case Asm_rsp::OP_VR_DE:
			case Asm_rsp::OP_VR_LANE: {
				String flag = {};
				if (!rsp_template_operand_register(e, expr, &reg, &flag)) {
					return false;
				}
				i32 el = Asm_rsp::element_from_flag(type, flag);
				if (el < 0) {
					// a flag that does not fit, or a missing lane (register_missing_flag_reason),
					// was reported by the check
					return false;
				}
				element = cast(u32)el;
				break;
			}
			case Asm_rsp::OP_VC:
			case Asm_rsp::OP_ACC:
				// only a literal %vco/%vcc/%vce or %acc_hi/%acc_md/%acc_lo fills it
				// (operand_type_named_reg_class)
				if (!rsp_template_operand_register(e, expr, &reg, nullptr)) {
					return false;
				}
				break;
			case Asm_rsp::OP_SIMM16:
			case Asm_rsp::OP_UIMM16:
			case Asm_rsp::OP_SHAMT:
			case Asm_rsp::OP_CALL26:
			case Asm_rsp::OP_CP0:
			case Asm_rsp::OP_CODE10:
				if (!rsp_template_constant(expr, &value)) {
					error(expr, "Expected a constant immediate in an @(rsp) template");
					return false;
				}
				if (type == Asm_rsp::OP_CALL26 && e->AsmTemplate.is_whole_microcode) {
					// j/jal to a constant address, such as another whole Microcode's label: as
					// GNU as encodes it, the jump keeps the low 28 bits
					if ((value & 3) != 0) {
						error(expr, "'%.*s' jumps to 0x%llx, which is not word-aligned",
						      LIT(g_asm_rsp.mnemonic_strings[instr->mnemonic]), cast(unsigned long long)value);
						return false;
					}
					value &= 0x0FFFFFFF;
				}
				break;
			case Asm_rsp::OP_ADDR16: {
				// whole Microcode only (rsp_check_whole_microcode_forms): a branch to a constant
				// address, such as another whole Microcode's label, relative to the slot's address
				// as GNU as and ld encode a branch to an absolute symbol
				i64 address = 0;
				if (!rsp_template_constant(expr, &address)) {
					error(expr, "Expected a constant address in an @(rsp) template");
					return false;
				}
				i64 slot = e->AsmTemplate.rsp_origin + 4*cast(i64)(pc + 1);
				if ((address & 3) != 0) {
					error(expr, "'%.*s' branches to 0x%llx, which is not word-aligned",
					      LIT(g_asm_rsp.mnemonic_strings[instr->mnemonic]), cast(unsigned long long)address);
					return false;
				}
				value = (address - slot) / 4;
				if (value < -32768 || value > 32767) {
					error(expr, "'%.*s' branches %lld instructions to 0x%llx, beyond the -32768..=32767 a branch reaches",
					      LIT(g_asm_rsp.mnemonic_strings[instr->mnemonic]), cast(long long)value, cast(unsigned long long)address);
					return false;
				}
				break;
			}
			case Asm_rsp::OP_MEM:
			case Asm_rsp::OP_VMEM: {
				Ast *m = unparen_expr(expr);
				if (m == nullptr || m->kind != Ast_AsmMemoryOperand) {
					return false;
				}
				AsmMemClassify const &cl = m->AsmMemoryOperand.classify;
				if (cl.base == nullptr || cl.index != nullptr || cl.label != nullptr) {
					error(expr, "An @(rsp) memory operand is a base register plus a constant displacement");
					return false;
				}
				if (!rsp_template_operand_register(e, cl.base, &reg, nullptr)) {
					return false;
				}
				value = cl.has_disp_const ? cl.disp_total : 0;
				if (type == Asm_rsp::OP_VMEM) {
					i64 size = g_asm_rsp.memory_disp_scale(form, type);
					if (value % size != 0) {
						return false; // reported by the check
					}
					value /= size;
				}
				break;
			}
			case Asm_rsp::OP_REL16: {
				Ast *l = unparen_expr(expr);
				Entity *le = nullptr;
				if (l != nullptr && l->kind == Ast_AsmLabelDecl) {
					le = entity_of_node(l->AsmLabelDecl.name);
				}
				i32 *target = (le != nullptr && le->kind == Entity_Label) ? map_get(&label_index, le->Label.node) : nullptr;
				if (target == nullptr) {
					error(expr, "Expected a label of this template");
					return false;
				}
				value = cast(i64)*target - cast(i64)(pc + 1);
				if (value < -32768 || value > 32767) {
					error(expr, "'%.*s' branches %lld instructions, beyond the -32768..=32767 a branch reaches",
					      LIT(g_asm_rsp.mnemonic_strings[instr->mnemonic]), cast(long long)value);
					return false;
				}
				break;
			}
			case Asm_rsp::OP_LABEL26:
			case Asm_rsp::OP_LABEL_LO16: {
				// whole Microcode only (rsp_check_whole_microcode_forms): the label's address
				Ast *l = unparen_expr(expr);
				Entity *le = nullptr;
				if (l != nullptr && l->kind == Ast_AsmLabelDecl) {
					le = entity_of_node(l->AsmLabelDecl.name);
				}
				i32 *target = (le != nullptr && le->kind == Entity_Label) ? map_get(&label_index, le->Label.node) : nullptr;
				if (target == nullptr || !e->AsmTemplate.is_whole_microcode) {
					error(expr, "Expected a label of this template");
					return false;
				}
				i64 address = e->AsmTemplate.rsp_origin + 4*cast(i64)*target;
				// as GNU as encodes them: a jump keeps the low 28 bits, %lo() the low 16
				value = type == Asm_rsp::OP_LABEL26 ? (address & 0x0FFFFFFF) : (address & 0xFFFF);
				break;
			}
			default:
				GB_PANIC("unhandled RSP operand type %d", cast(int)type);
			}
			word |= Asm_rsp::encode_field(enc, reg, element, value, &fits);
		}
		if (!fits) {
			return false; // a value the check reported out of range
		}

		RspCodeLine line = {};
		line.word = word;
		line.line = cast(i32)ast_token(instruction).pos.line;
		array_add(out, line);
		pc += 1;
	}
	return true;
}

// `#unroll for` in an @(rsp) body, expanded before the body's check
//
//     #unroll for lane in 0..<4 { sw %t4, [scratch + (16 + 4*lane)] }  // a constant range
//     #unroll for off in OFFSETS { sw %t0, [p + off] }                 // a constant fixed array
//     #unroll for r, i in {%v10..=%v14} { lqv %r.e0, [scratch + (16*i)] } // a register group
//
// Each iteration is a copy of the body. An integer loop variable becomes a constant
// literal wherever it is named in a value: an immediate, a memory term, any constant
// expression, a type's count (`size_of([i+1]u32)`). It is not replaced where a name is
// declared or names a field: a selector's field, a compound literal's `field = `,
// `offset_of`'s field, or inside a struct, union, enum, bit_field or procedure type. A
// register loop variable is spelled as a register, `%r` (with any accessor, `%r.e0`) or
// bare `r` as an operand, and stands for the iteration's register. A register range
// steps the number at the end of the name upward and keeps its digit count
// (`%v08..=%v11`, `%t0..<%t4`). The second name, when given, is the iteration's index.
// The copies keep the body's tokens, so an error inside an unrolled body is reported at
// the body's line (once, for the first iteration that has it) and each word's `line` is
// the body line it came from. A label can't be declared inside an unrolled body: each
// copy would declare it again.
//
// The template's `#unroll for`s expand to at most RSP_UNROLL_MAX instructions in all
// (IMEM's words, and upstream's MAX_INLINE_FOR_DEPTH); an iteration that expands to no
// instruction counts as one, so nested empty bodies can't run unbounded.

enum : isize { RSP_UNROLL_MAX = 1024 };

struct RspUnrollBinding {
	String name;
	String reg;   // a register loop variable's register, without '%'
	i64    value; // an integer loop variable's value
};

struct RspUnrollState {
	CheckerContext *ctx;
	Entity         *e;
	isize           cost; // instructions expanded, plus iterations that expanded to none
	bool            over; // `cost` passed RSP_UNROLL_MAX: nothing more is expanded
};

gb_internal RspUnrollBinding const *rsp_unroll_find(Array<RspUnrollBinding> const &bindings, String const &name) {
	for (isize i = bindings.count-1; i >= 0; i--) {
		if (bindings[i].name == name) {
			return &bindings[i];
		}
	}
	return nullptr;
}

gb_internal Ast *rsp_unroll_literal(Ast *at, i64 value) {
	Token token = ast_token(at);
	token.kind = Token_Integer;
	char buf[32] = {};
	snprintf(buf, gb_size_of(buf), "%lld", cast(long long)value);
	token.string = copy_string(permanent_allocator(), make_string_c(buf));
	Ast *lit = alloc_ast_node(at->file(), Ast_BasicLit);
	lit->BasicLit.token = token;
	lit->tav.mode = Addressing_Constant;
	lit->tav.set_value(exact_value_i64(value));
	return lit;
}

// Calls `f(&child, is_operand)` for each child of `node` in which a loop variable names
// a value. `is_operand`: the child is an instruction operand or memory term, where a
// register variable may stand bare. Declarations of names (struct, union, enum,
// bit_field and procedure types, procedure literals) are not entered.
template <typename F>
gb_internal void rsp_unroll_each_child(Ast *node, F const &f) {
	switch (node->kind) {
	case Ast_AsmInstruction:
		for (Ast *&op : node->AsmInstruction.operands) f(&op, true);
		break;
	case Ast_AsmDirective:
		for (Ast *&op : node->AsmDirective.operands) f(&op, true);
		break;
	case Ast_AsmMemoryOperand:
		f(&node->AsmMemoryOperand.segment_override, true);
		for (Ast *&term : node->AsmMemoryOperand.terms) f(&term, true);
		f(&node->AsmMemoryOperand.type, false);
		break;
	case Ast_AsmMemoryTerm:
		f(&node->AsmMemoryTerm.operand, true);
		f(&node->AsmMemoryTerm.scale, false);
		break;
	case Ast_AsmRegisterGroup:
		for (Ast *&r : node->AsmRegisterGroup.registers) f(&r, true);
		break;

	case Ast_UnaryExpr:  f(&node->UnaryExpr.expr, false); break;
	case Ast_BinaryExpr: f(&node->BinaryExpr.left, false); f(&node->BinaryExpr.right, false); break;
	case Ast_ParenExpr:  f(&node->ParenExpr.expr, false); break;
	case Ast_SelectorExpr: f(&node->SelectorExpr.expr, false); break; // the selector names a field
	case Ast_SelectorCallExpr:
		f(&node->SelectorCallExpr.expr, false);
		f(&node->SelectorCallExpr.call, false);
		break;
	case Ast_IndexExpr: f(&node->IndexExpr.expr, false); f(&node->IndexExpr.index, false); break;
	case Ast_MatrixIndexExpr:
		f(&node->MatrixIndexExpr.expr, false);
		f(&node->MatrixIndexExpr.row_index, false);
		f(&node->MatrixIndexExpr.column_index, false);
		break;
	case Ast_DerefExpr: f(&node->DerefExpr.expr, false); break;
	case Ast_SliceExpr:
		f(&node->SliceExpr.expr, false);
		f(&node->SliceExpr.low, false);
		f(&node->SliceExpr.high, false);
		break;
	case Ast_CallExpr: {
		// `offset_of(T, field)` names a field, not a value
		Ast *proc = unparen_expr(node->CallExpr.proc);
		bool names_field = proc != nullptr && proc->kind == Ast_Ident &&
		                   (proc->Ident.token.string == "offset_of" || proc->Ident.token.string == "offset_of_by_string");
		f(&node->CallExpr.proc, false);
		for_array(i, node->CallExpr.args) {
			if (!(names_field && i > 0)) {
				f(&node->CallExpr.args[i], false);
			}
		}
		break;
	}
	case Ast_FieldValue:
		// `{x = 1}` names a struct field; `{2 = x}` and `{0..<2 = x}` are indices
		if (node->FieldValue.field != nullptr && node->FieldValue.field->kind != Ast_Ident) {
			f(&node->FieldValue.field, false);
		}
		f(&node->FieldValue.value, false);
		break;
	case Ast_TernaryIfExpr:
		f(&node->TernaryIfExpr.x, false); f(&node->TernaryIfExpr.cond, false); f(&node->TernaryIfExpr.y, false);
		break;
	case Ast_TernaryWhenExpr:
		f(&node->TernaryWhenExpr.x, false); f(&node->TernaryWhenExpr.cond, false); f(&node->TernaryWhenExpr.y, false);
		break;
	case Ast_OrElseExpr:    f(&node->OrElseExpr.x, false); f(&node->OrElseExpr.y, false); break;
	case Ast_TypeAssertion: f(&node->TypeAssertion.expr, false); f(&node->TypeAssertion.type, false); break;
	case Ast_TypeCast:      f(&node->TypeCast.type, false); f(&node->TypeCast.expr, false); break;
	case Ast_AutoCast:      f(&node->AutoCast.expr, false); break;
	case Ast_CompoundLit:
		f(&node->CompoundLit.type, false);
		for (Ast *&elem : node->CompoundLit.elems) f(&elem, false);
		break;
	case Ast_TagExpr:  f(&node->TagExpr.expr, false); break;
	case Ast_Ellipsis: f(&node->Ellipsis.expr, false); break;

	case Ast_PointerType:      f(&node->PointerType.type, false); break;
	case Ast_MultiPointerType: f(&node->MultiPointerType.type, false); break;
	case Ast_ArrayType:        f(&node->ArrayType.count, false); f(&node->ArrayType.elem, false); break;
	case Ast_DynamicArrayType: f(&node->DynamicArrayType.elem, false); break;
	case Ast_FixedCapacityDynamicArrayType:
		f(&node->FixedCapacityDynamicArrayType.capacity, false);
		f(&node->FixedCapacityDynamicArrayType.elem, false);
		break;
	case Ast_DistinctType: f(&node->DistinctType.type, false); break;
	case Ast_HelperType:   f(&node->HelperType.type, false); break;
	case Ast_MapType:      f(&node->MapType.key, false); f(&node->MapType.value, false); break;
	case Ast_BitSetType:   f(&node->BitSetType.elem, false); f(&node->BitSetType.underlying, false); break;
	case Ast_MatrixType:
		f(&node->MatrixType.row_count, false);
		f(&node->MatrixType.column_count, false);
		f(&node->MatrixType.elem, false);
		break;
	}
}

// Replaces the loop variables in a copy of the body.
gb_internal void rsp_unroll_substitute(Ast **slot, Array<RspUnrollBinding> const &b, bool is_operand) {
	Ast *node = *slot;
	if (node == nullptr) {
		return;
	}
	switch (node->kind) {
	case Ast_Ident: {
		RspUnrollBinding const *found = rsp_unroll_find(b, node->Ident.token.string);
		if (found == nullptr) {
			return;
		}
		if (found->reg.len == 0) {
			*slot = rsp_unroll_literal(node, found->value);
		} else if (is_operand) {
			Ast *reg = alloc_ast_node(node->file(), Ast_AsmRegister);
			reg->AsmRegister.token = node->Ident.token;
			reg->AsmRegister.token.kind = Token_Mod;
			reg->AsmRegister.name = node->Ident.token;
			reg->AsmRegister.name.string = found->reg;
			*slot = reg;
		} else {
			error(node, "'%.*s' is the register variable of an '#unroll for', named as an operand (%%%.*s, %%%.*s.e0 or %.*s); it has no value in an expression",
			      LIT(found->name), LIT(found->name), LIT(found->name), LIT(found->name));
			Ast *bad = alloc_ast_node(node->file(), Ast_BadExpr);
			bad->BadExpr.begin = node->Ident.token;
			bad->BadExpr.end   = node->Ident.token;
			*slot = bad;
		}
		return;
	}
	case Ast_AsmRegister: {
		RspUnrollBinding const *found = rsp_unroll_find(b, node->AsmRegister.name.string);
		if (found != nullptr && found->reg.len != 0) {
			node->AsmRegister.name.string = found->reg;
		}
		return;
	}
	}
	rsp_unroll_each_child(node, [&](Ast **child, bool child_is_operand) {
		rsp_unroll_substitute(child, b, child_is_operand);
	});
}

// A parameter's value is a register's at run time, not a constant: reports the first
// parameter named in `expr`'s values.
gb_internal bool rsp_unroll_names_parameter(Entity *e, Ast *expr) {
	if (expr == nullptr) {
		return false;
	}
	if (expr->kind == Ast_Ident) {
		if (scope_lookup_current(e->AsmTemplate.param_scope, expr->Ident.interned, expr->Ident.hash) == nullptr) {
			return false;
		}
		error(expr, "'%.*s' is a parameter of the template, a register at run time; an '#unroll for' iterates over constants",
		      LIT(expr->Ident.token.string));
		return true;
	}
	bool found = false;
	rsp_unroll_each_child(expr, [&](Ast **child, bool) {
		found = found || rsp_unroll_names_parameter(e, *child);
	});
	return found;
}

struct RspUnrollValue {
	String reg;   // a register group's register
	i64    value; // otherwise, the integer
};

// "v10" -> ("v", 10, 2 digits). False when the name has no number at its end.
gb_internal bool rsp_unroll_split_register(String const &name, String *prefix_, i64 *number_, isize *digits_) {
	isize n = name.len;
	while (n > 0 && gb_char_is_digit(cast(char)name[n-1])) {
		n -= 1;
	}
	if (n == name.len || name.len - n > 4) {
		return false;
	}
	*prefix_ = substring(name, 0, n);
	*digits_ = name.len - n;
	i64 number = 0;
	for (isize i = n; i < name.len; i++) {
		number = number*10 + (name[i] - '0');
	}
	*number_ = number;
	return true;
}

gb_internal bool rsp_unroll_group_values(Ast *group, Array<RspUnrollValue> *values) {
	ast_node(rg, AsmRegisterGroup, group);
	for (Ast *r : rg->registers) {
		if (r == nullptr || r->kind != Ast_AsmRegister || r->AsmRegister.flag.kind == Token_Ident) {
			error(r ? r : group, "An '#unroll for' register group holds registers without accessors, such as {%%v10..=%%v14} or {%%t0, %%t2}");
			return false;
		}
	}
	if (rg->range_token.kind == Token_RangeHalf || rg->range_token.kind == Token_RangeFull) {
		String lo_name = rg->registers[0]->AsmRegister.name.string;
		String hi_name = rg->registers[1]->AsmRegister.name.string;
		String lo_prefix = {}, hi_prefix = {};
		i64 lo = 0, hi = 0;
		isize lo_digits = 0, hi_digits = 0;
		if (!rsp_unroll_split_register(lo_name, &lo_prefix, &lo, &lo_digits) ||
		    !rsp_unroll_split_register(hi_name, &hi_prefix, &hi, &hi_digits) ||
		    lo_prefix != hi_prefix) {
			error(group, "An '#unroll for' register range steps the number at the end of one register name, such as {%%v10..=%%v14}; got '%%%.*s' and '%%%.*s'",
			      LIT(lo_name), LIT(hi_name));
			return false;
		}
		if (hi < lo) {
			error(group, "An '#unroll for' register range steps upward, from its first register to its last; got '%%%.*s%.*s%%%.*s'",
			      LIT(lo_name), LIT(rg->range_token.string), LIT(hi_name));
			return false;
		}
		if (rg->range_token.kind == Token_RangeHalf) {
			hi -= 1;
		}
		for (i64 n = lo; n <= hi; n++) {
			char buf[64] = {};
			snprintf(buf, gb_size_of(buf), "%.*s%0*lld", LIT(lo_prefix), cast(int)lo_digits, cast(long long)n);
			RspUnrollValue v = {copy_string(permanent_allocator(), make_string_c(buf)), 0};
			array_add(values, v);
		}
	} else {
		for (Ast *r : rg->registers) {
			RspUnrollValue v = {r->AsmRegister.name.string, 0};
			array_add(values, v);
		}
	}
	for (RspUnrollValue const &v : *values) {
		if (g_asm_rsp.register_lookup(v.reg) == Asm_rsp::REG_INVALID) {
			error(group, "'%%%.*s' in this '#unroll for' register group is not an RSP register", LIT(v.reg));
			return false;
		}
	}
	return true;
}

// Whether a constant integer is in i64's range; an `#unroll for` value is an i64.
gb_internal bool rsp_unroll_fits_i64(Ast *at, ExactValue v, char const *what) {
	if (v.kind == ExactValue_Integer &&
	    compare_exact_values(Token_GtEq, v, exact_value_i64(INT64_MIN)) &&
	    compare_exact_values(Token_LtEq, v, exact_value_i64(INT64_MAX))) {
		return true;
	}
	gbString s = expr_to_string(at);
	error(at, "An '#unroll for' %s must fit in an i64, got '%s'", what, s);
	gb_string_free(s);
	return false;
}

gb_internal bool rsp_unroll_constant_integer(CheckerContext *ctx, Ast *expr, i64 *value_) {
	Operand o = {};
	check_expr(ctx, &o, expr);
	if (o.mode == Addressing_Invalid) {
		return false;
	}
	if (o.mode != Addressing_Constant || !is_type_integer(o.type)) {
		gbString s = expr_to_string(expr);
		error(expr, "An '#unroll for' range is of constant integers, got '%s'", s);
		gb_string_free(s);
		return false;
	}
	ExactValue v = exact_value_to_integer(o.value);
	if (!rsp_unroll_fits_i64(expr, v, "range bound")) {
		return false;
	}
	*value_ = exact_value_to_i64(v);
	return true;
}

gb_internal bool rsp_unroll_too_many(Ast *at, u64 count) {
	if (count <= RSP_UNROLL_MAX) {
		return false;
	}
	error(at, "Too many iterations for an '#unroll for' in an @(rsp) template, expected <= %lld, got %llu",
	      cast(long long)RSP_UNROLL_MAX, cast(unsigned long long)count);
	return true;
}

// The values an `#unroll for` takes, in order: a range's integers, a constant fixed
// array's elements (integers), or a register group's registers.
gb_internal bool rsp_unroll_values(CheckerContext *ctx, Entity *e, Ast *expr, Array<RspUnrollValue> *values) {
	if (expr->kind == Ast_AsmRegisterGroup) {
		return rsp_unroll_group_values(expr, values);
	}
	if (rsp_unroll_names_parameter(e, expr)) {
		return false;
	}
	Ast *range = unparen_expr(expr);
	if (is_ast_range(range)) {
		ast_node(be, BinaryExpr, range);
		i64 lo = 0, hi = 0;
		if (!rsp_unroll_constant_integer(ctx, be->left, &lo) || !rsp_unroll_constant_integer(ctx, be->right, &hi)) {
			return false;
		}
		// the count, from bounds that fit in an i64, before any iteration
		u64 count = 0;
		if (be->op.kind == Token_RangeHalf) {
			count = hi > lo ? cast(u64)hi - cast(u64)lo : 0;
		} else if (hi >= lo) {
			u64 span = cast(u64)hi - cast(u64)lo;
			count = span == UINT64_MAX ? UINT64_MAX : span + 1;
		}
		if (rsp_unroll_too_many(expr, count)) {
			return false;
		}
		for (u64 k = 0; k < count; k++) {
			RspUnrollValue v = {{}, cast(i64)(cast(u64)lo + k)};
			array_add(values, v);
		}
		return true;
	}

	Operand o = {};
	check_expr(ctx, &o, expr);
	if (o.mode == Addressing_Invalid) {
		return false;
	}
	Type *t = base_type(o.type);
	if (is_type_slice(o.type) || is_type_dynamic_array(o.type)) {
		// as upstream's `#unroll for`, which iterates over a fixed length
		ERROR_BLOCK();
		gbString s = expr_to_string(expr);
		gbString ts = type_to_string(o.type);
		error(expr, "Cannot iterate over '%s' of type '%s' in an '#unroll for' statement", s, ts);
		gbString es = type_to_string(t->kind == Type_Slice ? t->Slice.elem : t->DynamicArray.elem);
		error_line("\tSuggestion: declare the constant as a fixed array, '[?]%s{...}'\n", es);
		gb_string_free(es);
		gb_string_free(ts);
		gb_string_free(s);
		return false;
	}
	if (o.mode != Addressing_Constant || o.value.kind != ExactValue_Compound || t->kind != Type_Array || !is_type_integer(t->Array.elem) ||
	    o.value.value_compound == nullptr || o.value.value_compound->kind != Ast_CompoundLit) {
		gbString s = expr_to_string(expr);
		gbString ts = type_to_string(o.type);
		error(expr, "An '#unroll for' in an @(rsp) template iterates over a constant range, a constant fixed array of integers or a register group, got '%s' of type '%s'", s, ts);
		gb_string_free(ts);
		gb_string_free(s);
		return false;
	}
	ast_node(cl, CompoundLit, o.value.value_compound);
	if (rsp_unroll_too_many(expr, cast(u64)t->Array.count)) {
		return false;
	}
	for (i64 k = 0; k < t->Array.count; k++) {
		Ast *elem = constant_compound_elem_node(cl, k);
		RspUnrollValue v = {};
		if (elem != nullptr) { // an element left out of an array literal is zero
			ExactValue ev = exact_value_to_integer(elem->tav.value());
			if (elem->tav.mode != Addressing_Constant || ev.kind != ExactValue_Integer) {
				error(elem, "An '#unroll for' element must be a constant integer");
				return false;
			}
			if (!rsp_unroll_fits_i64(elem, ev, "element")) {
				return false;
			}
			v.value = exact_value_to_i64(ev);
		}
		array_add(values, v);
	}
	return true;
}

gb_internal bool rsp_unroll_bind(Entity *e, Array<RspUnrollBinding> *b, Ast *name, Ast *other) {
	if (name == nullptr || is_blank_ident(name)) {
		return false;
	}
	ast_node(at, AsmTemplate, e->AsmTemplate.node);
	String s = name->Ident.token.string;
	char const *why = nullptr;
	if (other != nullptr && other->kind == Ast_Ident && other->Ident.token.string == s) {
		error(name, "'#unroll for' variable '%.*s' is declared twice in this '#unroll for'; give the value and the index different names", LIT(s));
		return false;
	}
	if (scope_lookup_current(e->AsmTemplate.param_scope, name->Ident.interned, name->Ident.hash) != nullptr) {
		why = "a parameter of the template";
	} else if (rsp_unroll_find(*b, s) != nullptr) {
		why = "the variable of an enclosing '#unroll for'";
	} else if (g_asm_rsp.register_lookup(s) != Asm_rsp::REG_INVALID) {
		why = "an RSP register's name";
	} else {
		// the specs are declared after the expansion (check_asm_specs), so they are
		// compared by name: `[word: u32 = %t2]`
		for (Ast *spec : at->specs) {
			Ast *spec_name = spec != nullptr && spec->kind == Ast_AsmSpec ? spec->AsmSpec.name : nullptr;
			if (spec_name != nullptr && spec_name->kind == Ast_Ident && spec_name->Ident.token.string == s) {
				why = "a scratch register of the template";
				break;
			}
		}
	}
	if (why != nullptr) {
		error(name, "'#unroll for' variable '%.*s' is %s; choose another name", LIT(s), why);
		return false;
	}
	RspUnrollBinding binding = {s};
	array_add(b, binding);
	return true;
}

// Counts toward the template's RSP_UNROLL_MAX; false once it is passed.
gb_internal bool rsp_unroll_spend(RspUnrollState *state) {
	state->cost += 1;
	if (state->cost > RSP_UNROLL_MAX) {
		state->over = true;
	}
	return !state->over;
}

gb_internal void rsp_unroll_expand(RspUnrollState *state, Slice<Ast *> const &body,
                                   Array<RspUnrollBinding> const &bindings, Array<Ast *> *out) {
	bool outermost = bindings.count == 0;
	for (Ast *node : body) {
		if (state->over) {
			return;
		}
		if (node->kind != Ast_AsmUnroll) {
			if (outermost) {
				array_add(out, node);
			} else if (rsp_unroll_spend(state)) {
				Ast *copy = clone_ast(node); // each iteration's nodes are its own, even with no variable named
				rsp_unroll_substitute(&copy, bindings, false);
				array_add(out, copy);
			}
			continue;
		}

		ast_node(u, AsmUnroll, node);
		bool ok = true;
		for (Ast *inner : u->instructions) {
			if (inner->kind == Ast_AsmLabelDecl) {
				error(inner, "An asm label can't be declared inside an '#unroll for' body: each iteration would declare it again");
				ok = false;
			}
		}
		Ast *expr = clone_ast(u->expr);
		rsp_unroll_substitute(&expr, bindings, false);
		Array<RspUnrollValue> values = {};
		array_init(&values, heap_allocator());
		defer (array_free(&values));
		ok = rsp_unroll_values(state->ctx, state->e, expr, &values) && ok;

		Array<RspUnrollBinding> inner = {};
		array_init(&inner, heap_allocator(), 0, bindings.count + 2);
		defer (array_free(&inner));
		array_add_elems(&inner, bindings.data, bindings.count);
		bool has_val0 = rsp_unroll_bind(state->e, &inner, u->val0, nullptr);
		bool has_val1 = rsp_unroll_bind(state->e, &inner, u->val1, u->val0);
		ok = ok && (has_val0 || u->val0 == nullptr || is_blank_ident(u->val0))
		        && (has_val1 || u->val1 == nullptr || is_blank_ident(u->val1));
		if (!ok) {
			continue;
		}
		for_array(k, values) {
			isize at = bindings.count;
			if (has_val0) {
				inner[at].reg   = values[k].reg;
				inner[at].value = values[k].value;
				at += 1;
			}
			if (has_val1) {
				inner[at].value = cast(i64)k; // the index
			}
			isize before = out->count;
			rsp_unroll_expand(state, u->instructions, inner, out);
			if (state->over) {
				break;
			}
			if (out->count == before && !rsp_unroll_spend(state)) {
				break;
			}
		}
		if (state->over && outermost) {
			error(node, "'#unroll for' expands past %lld instructions in this @(rsp) template, IMEM's size; an iteration with no instruction counts as one",
			      cast(long long)RSP_UNROLL_MAX);
		}
	}
}

// Replaces each `#unroll for` in the template's body with its iterations.
gb_internal void rsp_expand_unrolls(CheckerContext *ctx, Entity *e) {
	ast_node(at, AsmTemplate, e->AsmTemplate.node);
	bool any = false;
	for (Ast *node : at->instructions) {
		any |= node->kind == Ast_AsmUnroll;
	}
	if (!any) {
		return;
	}
	Array<Ast *> out = {};
	array_init(&out, heap_allocator());
	Array<RspUnrollBinding> none = {};
	RspUnrollState state = {ctx, e};
	rsp_unroll_expand(&state, at->instructions, none, &out);
	at->instructions = slice_from_array(out);
}

// A name the specification block pins, spelled as a register (`%colour`, or with an
// accessor, `%colour.e3`), is its pinned register: a bare name has no accessor, so this is
// how a vector parameter takes a lane. Each such operand is renamed before the body's
// check, which then sees the register; a register's own name is never a pinned name.
gb_internal void rsp_rename_pinned_registers(Ast *node, Array<RspUnrollBinding> const &pins) {
	if (node == nullptr) {
		return;
	}
	if (node->kind == Ast_AsmRegister) {
		if (g_asm_rsp.register_lookup(node->AsmRegister.name.string) == Asm_rsp::REG_INVALID) {
			if (RspUnrollBinding const *found = rsp_unroll_find(pins, node->AsmRegister.name.string)) {
				node->AsmRegister.name.string = found->reg;
			}
		}
		return;
	}
	rsp_unroll_each_child(node, [&](Ast **child, bool) {
		rsp_rename_pinned_registers(*child, pins);
	});
}

gb_internal void rsp_expand_pinned_registers(Entity *e) {
	ast_node(at, AsmTemplate, e->AsmTemplate.node);
	Array<RspUnrollBinding> pins = {};
	array_init(&pins, heap_allocator());
	defer (array_free(&pins));
	for (Ast *spec : at->specs) {
		if (spec->kind != Ast_AsmSpec || spec->AsmSpec.name == nullptr || spec->AsmSpec.name->kind != Ast_Ident) {
			continue;
		}
		Ast *value = spec->AsmSpec.value;
		if (value == nullptr || value->kind != Ast_AsmRegister || value->AsmRegister.flag.kind == Token_Ident ||
		    g_asm_rsp.register_lookup(value->AsmRegister.name.string) == Asm_rsp::REG_INVALID) {
			continue; // not a register pin; the check reports what is wrong with it
		}
		array_add(&pins, RspUnrollBinding{spec->AsmSpec.name->Ident.token.string, value->AsmRegister.name.string});
	}
	if (pins.count == 0) {
		return;
	}
	for (Ast *instruction : at->instructions) {
		rsp_rename_pinned_registers(instruction, pins);
	}
}

// The check of an @(rsp) template's body, from its queued check or from a builtin
// that needs its words (check_asm_template_body_from_entity). It runs once.
gb_internal void check_rsp_template_body(CheckerContext *ctx, Entity *e, DeclInfo *d) {
	MUTEX_GUARD(&rsp_template_body_mutex);
	if (e->flags & EntityFlag_ProcBodyChecked) {
		return;
	}
	RspTemplateState *st = rsp_template_state(e);
	if (st->in_progress) {
		return; // re-entered through a builtin in its own body, which reports it
	}
	st->in_progress = true;
	// The table's whole-Microcode forms and registers, for the check and the encoder
	bool whole_before = g_asm_rsp.whole_microcode;
	g_asm_rsp.whole_microcode = e->AsmTemplate.is_whole_microcode;
	defer (g_asm_rsp.whole_microcode = whole_before);

	// The check is the template's, not the expression that asked for its words: a
	// builtin checked in a muted trial (a procedure group's candidates) must not mute it,
	// because it runs once.
	i32 mute_depth = global_error_context.mute_depth;
	global_error_context.mute_depth = 0;
	i64 errors_before = thread_error_count();
	{
		AsmCheckTargetScope target(asm_hook_table_arch(&g_asm_rsp, 0), asm_hook_table_pointer_bits(&g_asm_rsp, 0));
		rsp_expand_unrolls(ctx, e);
		rsp_expand_pinned_registers(e);
		check_asm_template_body(&g_asm_rsp, ctx, e, d);
		rsp_check_routine_calls(e);
		rsp_check_whole_microcode_forms(e);
		rsp_check_parameter_types(e);
		rsp_check_template_layout_measures(e);
	}
	// Encode only a template whose check reported nothing (including any template its
	// operands took words from), so the encoder never repeats one of the check's errors.
	if (thread_error_count() == errors_before) {
		array_init(&st->lines, heap_allocator());
		string_map_init(&st->label_words);
		if (rsp_template_encode(e, &st->lines, &st->label_words)) {
			st->encoded = true;
		} else if (thread_error_count() == errors_before) {
			error(e->token, "'%.*s' could not be encoded for the RSP", LIT(e->token.string));
		}
	}
	global_error_context.mute_depth = mute_depth;

	st->in_progress = false;
	add_deps_from_child_to_parent(d);
	e->flags |= EntityFlag_ProcBodyChecked;
}

// The @(rsp) template a builtin's argument names, or nullptr, reported.
gb_internal Entity *rsp_template_argument(CheckerContext *c, Ast *call, String const &builtin_name) {
	ast_node(ce, CallExpr, call);
	Ast *arg = ce->args[0];

	Operand o = {};
	Ast *prev_hint = c->asm_template_hint;
	c->asm_template_hint = arg; // the one non-call position an asm template may be named in
	check_expr_or_type(c, &o, arg);
	c->asm_template_hint = prev_hint;
	if (o.mode == Addressing_Invalid) {
		return nullptr;
	}

	Entity *e = entity_of_node(arg);
	if (e == nullptr || e->kind != Entity_AsmTemplate) {
		gbString s = expr_to_string(arg);
		error(arg, "'%.*s' expects a declared @(rsp) asm template, got '%s'", LIT(builtin_name), s);
		gb_string_free(s);
		return nullptr;
	}
	if (e->AsmTemplate.arch != AsmTemplateArch_Rsp) {
		error(arg, "'%.*s' expects an @(rsp) asm template; '%.*s' is a CPU template", LIT(builtin_name), LIT(e->token.string));
		return nullptr;
	}
	if (e->type == nullptr || e->type == t_invalid || e->decl_info == nullptr) {
		return nullptr;
	}
	return e;
}

// The state of `e` once its body is checked, which this checks now if the queue has
// not: its pins and words come from that check. nullptr, reported, when `call` is in
// that check. Call with rsp_template_body_mutex held.
gb_internal RspTemplateState *rsp_template_checked(CheckerContext *c, Entity *e, Ast *call) {
	RspTemplateState *st = rsp_template_state(e);
	if (st->in_progress) {
		gbString s = expr_to_string(call);
		error(call, "'%s' refers to the template being checked; an @(rsp) template's words cannot depend on its own", s);
		gb_string_free(s);
		return nullptr;
	}
	if ((e->flags & EntityFlag_ProcBodyChecked) == 0) {
		UntypedExprInfoMap untyped = {};
		map_init(&untyped);
		check_queued_asm_template_body(c->checker, e, &untyped);
		map_destroy(&untyped);
	}
	return st;
}

gb_internal bool check_rsp_template_code(CheckerContext *c, Operand *operand, Ast *call, String const &builtin_name) {
	GB_ASSERT(t_rsp_code_line != nullptr);
	GB_ASSERT(type_size_of(t_rsp_code_line) == gb_size_of(RspCodeLine));

	// Without words (an error has been reported), the value is still an
	// `[]Rsp_Code_Line` constant, an empty one, so nothing that uses it adds errors.
	operand->mode  = Addressing_Constant;
	operand->type  = alloc_type_slice(t_rsp_code_line);
	operand->value = exact_value_string(make_string(permanent_alloc_array<u8>(1), 0));

	Entity *e = rsp_template_argument(c, call, builtin_name);
	if (e == nullptr) {
		return true;
	}

	MUTEX_GUARD(&rsp_template_body_mutex);
	RspTemplateState *st = rsp_template_checked(c, e, call);
	if (st == nullptr || !st->encoded) {
		return true; // its check reported why
	}

	// The elements' bytes in the build target's byte order, as an `[]Rsp_Code_Line` holds them
	auto const &lines = st->lines;
	bool big_endian = target_endians[build_context.metrics.arch] == TargetEndian_Big;
	isize size = lines.count * gb_size_of(RspCodeLine);
	u8 *bytes = permanent_alloc_array<u8>(gb_max(size, 1));
	for_array(i, lines) {
		u32 fields[2] = {lines[i].word, cast(u32)lines[i].line};
		for (isize f = 0; f < 2; f++) {
			for (isize b = 0; b < 4; b++) {
				isize shift = big_endian ? 8*(3-b) : 8*b;
				bytes[i*8 + f*4 + b] = cast(u8)(fields[f] >> shift);
			}
		}
	}
	operand->value = exact_value_string(make_string(bytes, size));
	return true;
}

// The template's declaration as a runtime.Source_Code_Location: its file, the line and
// column of its name, and its name as the procedure. A value, like #location; the LLVM
// backend builds it (lb_build_builtin_proc). It does not need the body checked.
gb_internal bool check_rsp_template_location(CheckerContext *c, Operand *operand, Ast *call, String const &builtin_name) {
	Entity *e = rsp_template_argument(c, call, builtin_name);
	if (e == nullptr) {
		return false;
	}
	init_core_source_code_location(c->checker);
	operand->mode = Addressing_Value;
	operand->type = t_source_code_location;
	return true;
}

// Routines: an @(rsp) template another one calls with `jal (routine)`.
//
// The jal encodes the routine's address, which the compiler assigns: the first
// routine it meets gets RSP_ROUTINE_ADDRESS_BASE, the next one 4 more, and so on.
// The addresses are above IMEM, so no template's jal can reach real code by them;
// intrinsics.rsp_template_address gives the generator the same address, so it can
// tell which routine each jal calls and link the call to the code it emits for it.
#define RSP_ROUTINE_ADDRESS_BASE 0x0F000000u

gb_global PtrMap<Entity *, u32> rsp_routine_addresses; // guarded by rsp_template_body_mutex
gb_global bool                  rsp_routine_addresses_init;

gb_internal u32 rsp_routine_address(Entity *routine) {
	MUTEX_GUARD(&rsp_template_body_mutex);
	if (!rsp_routine_addresses_init) {
		map_init(&rsp_routine_addresses);
		rsp_routine_addresses_init = true;
	}
	u32 *found = map_get(&rsp_routine_addresses, routine);
	if (found != nullptr) {
		return *found;
	}
	u32 address = RSP_ROUTINE_ADDRESS_BASE + 4*cast(u32)rsp_routine_addresses.count;
	map_set(&rsp_routine_addresses, routine, address);
	return address;
}

// The @(rsp) template a parenthesised operand names, as `(routine)` or `(pkg.routine)`,
// or nullptr when it names something else.
gb_internal Entity *rsp_template_routine_named(Entity *tmpl, Ast *expr) {
	if (expr == nullptr || expr->kind != Ast_ParenExpr) {
		return nullptr;
	}
	Ast *inner = unparen_expr(expr);
	Scope *scope = tmpl->AsmTemplate.param_scope->parent;
	Entity *found = nullptr;
	if (inner->kind == Ast_Ident) {
		found = scope_lookup(scope, inner->Ident.interned, inner->Ident.hash);
	} else if (inner->kind == Ast_SelectorExpr) {
		Ast *lhs = unparen_expr(inner->SelectorExpr.expr);
		Ast *sel = inner->SelectorExpr.selector;
		if (lhs == nullptr || lhs->kind != Ast_Ident || sel == nullptr || sel->kind != Ast_Ident) {
			return nullptr;
		}
		Entity *pkg = scope_lookup(scope, lhs->Ident.interned, lhs->Ident.hash);
		if (pkg == nullptr || pkg->kind != Entity_ImportName) {
			return nullptr;
		}
		found = scope_lookup_current(pkg->ImportName.scope, sel->Ident.interned, sel->Ident.hash);
	}
	if (found == nullptr || found->kind != Entity_AsmTemplate || found->AsmTemplate.arch != AsmTemplateArch_Rsp) {
		return nullptr;
	}
	return found;
}

// Records the uses of `(routine)` or `(pkg.routine)`, which rsp_template_routine_named
// found to name `routine`, and gives it and its inner expression the constant `value`.
gb_internal void rsp_template_name_use(CheckerContext *ctx, Entity *tmpl, Ast *paren, Entity *routine, Operand *operand, i64 value) {
	Ast *inner = unparen_expr(paren);
	Ast *named = inner;
	if (inner->kind == Ast_SelectorExpr) {
		Ast *lhs = unparen_expr(inner->SelectorExpr.expr);
		add_entity_use(ctx, lhs, scope_lookup(tmpl->AsmTemplate.param_scope->parent, lhs->Ident.interned, lhs->Ident.hash));
		named = inner->SelectorExpr.selector;
	}
	named->Ident.entity = routine;
	add_entity_use(ctx, named, routine);
	operand->mode  = Addressing_Constant;
	operand->type  = t_untyped_integer;
	operand->value = exact_value_i64(value);
	add_type_and_value(ctx, inner, operand->mode, operand->type, operand->value);
	add_type_and_value(ctx, paren, operand->mode, operand->type, operand->value);
}

// An operand naming another @(rsp) template is that routine's address, a constant. In
// whole Microcode, which reaches only real addresses, one naming another whole Microcode
// is its rsp_origin, its first instruction, and one naming a routine is an error.
gb_internal bool rsp_template_routine_operand(CheckerContext *ctx, Entity *tmpl, Operand *operand, Ast *expr) {
	Entity *routine = rsp_template_routine_named(tmpl, expr);
	if (routine == nullptr) {
		return false;
	}
	if (tmpl->AsmTemplate.is_whole_microcode) {
		check_entity_decl(ctx, routine, routine->decl_info, nullptr); // its signature says whether it is whole Microcode
	}
	i64 value = 0;
	if (!tmpl->AsmTemplate.is_whole_microcode) {
		value = rsp_routine_address(routine);
	} else if (routine->AsmTemplate.is_whole_microcode) {
		value = routine->AsmTemplate.rsp_origin;
	} else {
		error(expr, "'%.*s' is a routine, which Odin64's generator places; whole Microcode, @(rsp, rsp_origin = A), "
		      "reaches another whole Microcode's start as '(t)' or its label as '(t).label'", LIT(routine->token.string));
	}
	rsp_template_name_use(ctx, tmpl, expr, routine, operand, value);
	return true;
}

// `(t).label` or `(pkg.t).label` in whole Microcode: the address of `.label` in whole
// Microcode `t`, `t`'s rsp_origin + 4*index, a constant, such as rspq's kernel loop an
// overlay jumps back to. It checks `t` now, if the queue has not, for its label indices.
gb_internal bool rsp_template_label_operand(CheckerContext *ctx, Entity *tmpl, Operand *operand, Ast *expr) {
	if (expr == nullptr || expr->kind != Ast_SelectorExpr) {
		return false;
	}
	Ast *lhs = expr->SelectorExpr.expr;
	Ast *sel = expr->SelectorExpr.selector;
	Entity *target = rsp_template_routine_named(tmpl, lhs);
	if (target == nullptr || sel == nullptr || sel->kind != Ast_Ident) {
		return false;
	}
	check_entity_decl(ctx, target, target->decl_info, nullptr); // its signature says whether it is whole Microcode
	String label = sel->Ident.token.string;
	Operand named = {};
	// Once reported, the operand is a placeholder constant, the start of `tmpl`, so the
	// instruction's form still matches and nothing repeats the error; `tmpl` has an
	// error, so it is not encoded.
	operand->expr  = expr;
	operand->mode  = Addressing_Constant;
	operand->type  = t_untyped_integer;
	operand->value = exact_value_i64(tmpl->AsmTemplate.rsp_origin);
	add_type_and_value(ctx, expr, operand->mode, operand->type, operand->value);
	if (target->type == nullptr || target->type == t_invalid || target->decl_info == nullptr) {
		error(expr, "'%.*s' has errors, so its label '.%.*s' has no address", LIT(target->token.string), LIT(label));
		return true;
	}
	if (!tmpl->AsmTemplate.is_whole_microcode) {
		error(expr, "'%.*s.%.*s' is a label's address, which only whole Microcode, @(rsp, rsp_origin = A), may name",
		      LIT(target->token.string), LIT(label));
		return true;
	}
	if (!target->AsmTemplate.is_whole_microcode) {
		error(lhs, "'%.*s' is a routine, which Odin64's generator places; '(t).label' names a label of whole Microcode, "
		      "@(rsp, rsp_origin = A)", LIT(target->token.string));
		return true;
	}
	if (target == tmpl) {
		error(expr, "'%.*s' is this template; name its own label as '.%.*s'", LIT(target->token.string), LIT(label));
		return true;
	}
	rsp_template_name_use(ctx, tmpl, lhs, target, &named, target->AsmTemplate.rsp_origin);
	MUTEX_GUARD(&rsp_template_body_mutex);
	RspTemplateState *st = rsp_template_checked(ctx, target, expr);
	if (st == nullptr) {
		return true; // a cycle back to `tmpl`, reported
	}
	if (!st->encoded) {
		error(expr, "'%.*s' has errors, so its label '.%.*s' has no address", LIT(target->token.string), LIT(label));
		return true;
	}
	i32 *index = string_map_get(&st->label_words, label);
	if (index == nullptr) {
		error(sel, "'%.*s' has no label '.%.*s'", LIT(target->token.string), LIT(label));
		return true;
	}
	operand->value = exact_value_i64(target->AsmTemplate.rsp_origin + 4*cast(i64)*index);
	add_type_and_value(ctx, expr, operand->mode, operand->type, operand->value);
	return true;
}

// jal's operand must name another @(rsp) template. Any other instruction's operand
// that names one is its address, which no 16-bit immediate holds, so the range
// check rejects it.
gb_internal void rsp_check_routine_calls(Entity *e) {
	ast_node(at, AsmTemplate, e->AsmTemplate.node);
	for (Ast *instruction : at->instructions) {
		if (instruction->kind != Ast_AsmInstruction) {
			continue;
		}
		ast_node(instr, AsmInstruction, instruction);
		if (instr->name == nullptr || instr->name->kind != Ast_Ident || instr->name->Ident.token.string != "jal" ||
		    instr->mnemonic == 0 || instr->valid_form_index < 0 || instr->operands.count != 1) {
			continue;
		}
		Ast *target = unparen_expr(instr->operands[0]);
		bool is_label = target != nullptr && target->kind == Ast_AsmLabelDecl;
		if (e->AsmTemplate.is_whole_microcode) {
			// a label of the template, or a constant address: another whole Microcode's
			// label, '(t).label' (rsp_template_label_operand), or start, '(t)'
			continue;
		}
		if (is_label) {
			error(instr->operands[0], "'jal' calls a label only in whole Microcode, @(rsp, rsp_origin = A); "
			      "a template calls another @(rsp) template by name, as 'jal (pkg.routine)'");
			continue;
		}
		Entity *routine = rsp_template_routine_named(e, instr->operands[0]);
		if (routine == e) {
			error(instr->operands[0], "'%.*s' calls itself; an @(rsp) template cannot", LIT(e->token.string));
		} else if (routine != nullptr && routine->AsmTemplate.is_whole_microcode) {
			error(instr->operands[0], "'%.*s' is whole Microcode, @(rsp, rsp_origin = A), which no template calls",
			      LIT(routine->token.string));
		} else if (routine == nullptr) {
			// at the mnemonic: a constant operand in parentheses has its own warning
			gbString s = expr_to_string(instr->operands[0]);
			error(instr->name, "'jal' calls an @(rsp) template by name, as 'jal (pkg.routine)'; '%s' is not one", s);
			gb_string_free(s);
		}
	}
}

// A label's address is an operand only in whole Microcode, @(rsp, rsp_origin = A): an
// `addiu` that takes one (`addiu %ra, %zero, .loop`, GNU as's `li ra, %lo(loop)`) and a `j` or
// `jal` to one. Elsewhere a template's code is placed by Odin64's generator, so the address
// is unknown; jal's case is rsp_check_routine_calls's.
gb_internal void rsp_check_whole_microcode_forms(Entity *e) {
	if (e->AsmTemplate.is_whole_microcode) {
		return;
	}
	ast_node(at, AsmTemplate, e->AsmTemplate.node);
	for (Ast *instruction : at->instructions) {
		if (instruction->kind != Ast_AsmInstruction) {
			continue;
		}
		ast_node(instr, AsmInstruction, instruction);
		if (instr->mnemonic == 0 || instr->mnemonic == Asm_rsp::M_JAL) {
			continue;
		}
		auto forms = g_asm_rsp.encoding_forms(instr->mnemonic);
		if (instr->valid_form_index < 0 || instr->valid_form_index >= forms.count) {
			continue;
		}
		auto const &form = forms[instr->valid_form_index];
		for_array(i, instr->operands) {
			auto type = form.ops[g_asm_rsp.form_explicit_slot(form, cast(int)i)];
			if (type == Asm_rsp::OP_LABEL26 || type == Asm_rsp::OP_LABEL_LO16) {
				error(instr->operands[i], "'%.*s' takes a label's address only in whole Microcode, @(rsp, rsp_origin = A), "
				      "whose address the compiler knows", LIT(g_asm_rsp.mnemonic_strings[instr->mnemonic]));
			} else if (type == Asm_rsp::OP_ADDR16) {
				error(instr->operands[i], "'%.*s' branches to a constant address only in whole Microcode, "
				      "@(rsp, rsp_origin = A), whose address the compiler knows; elsewhere it branches to a label of the template",
				      LIT(g_asm_rsp.mnemonic_strings[instr->mnemonic]));
			}
		}
	}
}

// A label's byte offset from the start of whole Microcode, as a constant u32, for data
// such as rspq's command table: `rsp_template_label_offset(kernel, "loop")` for `.loop:`.
gb_internal bool check_rsp_template_label_offset(CheckerContext *c, Operand *operand, Ast *call, String const &builtin_name) {
	ast_node(ce, CallExpr, call);
	operand->mode  = Addressing_Constant;
	operand->type  = t_u32;
	operand->value = exact_value_i64(0);

	Operand name = {};
	check_expr(c, &name, ce->args[1]);
	if (name.mode == Addressing_Invalid) {
		return true;
	}
	if (name.mode != Addressing_Constant || name.value.kind != ExactValue_String) {
		error(ce->args[1], "'%.*s' takes the label's name as a constant string", LIT(builtin_name));
		return true;
	}
	Entity *e = rsp_template_argument(c, call, builtin_name);
	if (e == nullptr) {
		return true;
	}
	if (!e->AsmTemplate.is_whole_microcode) {
		error(ce->args[0], "'%.*s' takes whole Microcode, @(rsp, rsp_origin = A); '%.*s' is placed by its generator",
		      LIT(builtin_name), LIT(e->token.string));
		return true;
	}
	MUTEX_GUARD(&rsp_template_body_mutex);
	RspTemplateState *st = rsp_template_checked(c, e, call);
	if (st == nullptr || !st->encoded) {
		return true; // its check reported why
	}
	String label = name.value.value_string;
	if (label.len > 0 && label[0] == '.') {
		label = substring(label, 1, label.len);
	}
	i32 *index = string_map_get(&st->label_words, label);
	if (index == nullptr) {
		error(ce->args[1], "'%.*s' has no label '.%.*s'", LIT(e->token.string), LIT(label));
		return true;
	}
	operand->value = exact_value_i64(4*cast(i64)*index);
	return true;
}

// The address a jal to the template encodes (rsp_routine_address), as a constant u32.
gb_internal bool check_rsp_template_address(CheckerContext *c, Operand *operand, Ast *call, String const &builtin_name) {
	operand->mode  = Addressing_Constant;
	operand->type  = t_u32;
	operand->value = exact_value_i64(0);
	Entity *e = rsp_template_argument(c, call, builtin_name);
	if (e == nullptr) {
		return true;
	}
	if (e->AsmTemplate.is_whole_microcode) {
		error(call, "'%.*s' is whole Microcode, @(rsp, rsp_origin = A), placed at its rsp_origin, not a routine",
		      LIT(e->token.string));
		return true;
	}
	operand->value = exact_value_i64(rsp_routine_address(e));
	return true;
}

// One parameter's pin, as an intrinsics.Rsp_Pin holds it: a GPR, or a vector register.
struct RspPin {
	u8 number;
	u8 vector;
};

// Each parameter's pin, in parameter order, as a constant built like rsp_template_code's.
gb_internal bool check_rsp_template_pins(CheckerContext *c, Operand *operand, Ast *call, String const &builtin_name) {
	GB_ASSERT(t_rsp_pin != nullptr);
	GB_ASSERT(type_size_of(t_rsp_pin) == gb_size_of(RspPin));
	operand->mode  = Addressing_Constant;
	operand->type  = alloc_type_slice(t_rsp_pin);
	operand->value = exact_value_string(make_string(permanent_alloc_array<u8>(1), 0));

	Entity *e = rsp_template_argument(c, call, builtin_name);
	if (e == nullptr) {
		return true;
	}
	MUTEX_GUARD(&rsp_template_body_mutex);
	if (rsp_template_checked(c, e, call) == nullptr) {
		return true;
	}
	bool whole_before = g_asm_rsp.whole_microcode;
	g_asm_rsp.whole_microcode = e->AsmTemplate.is_whole_microcode;
	defer (g_asm_rsp.whole_microcode = whole_before);
	auto const &decls = e->AsmTemplate.decls;
	isize count = 0;
	for (auto const &ed : decls) {
		if (ed.param_index >= 0) count += 1;
	}
	u8 *bytes = permanent_alloc_array<u8>(gb_max(count * gb_size_of(RspPin), 1));
	for (auto const &ed : decls) {
		if (ed.param_index < 0 || ed.param_index >= count) {
			continue;
		}
		String pin = ed.pin;
		if (pin.len == 0 && ed.tie >= 0 && ed.tie < decls.count) {
			pin = decls[ed.tie].pin;
		}
		auto r = g_asm_rsp.register_lookup(pin);
		if (r == Asm_rsp::REG_INVALID) {
			return true; // an unpinned parameter, which the template's check reports
		}
		bytes[ed.param_index*2 + 0] = cast(u8)g_asm_rsp.reg_number(r);
		bytes[ed.param_index*2 + 1] = g_asm_rsp.reg_class(g_asm_rsp.register_codes[r]) == Asm_rsp::REG_CLASS_VR;
	}
	operand->value = exact_value_string(make_string(bytes, count * gb_size_of(RspPin)));
	return true;
}
