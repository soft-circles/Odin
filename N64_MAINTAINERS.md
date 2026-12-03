# Maintaining Odin's Nintendo 64 target

This guide is the routine maintenance and release reference for the N64 target.
The user-facing contract is in [`N64_BUILD.md`](N64_BUILD.md); the raw binding
contract is in
[Odin64's binding guide](https://github.com/soft-circles/Odin64/blob/main/libdragon/README.md). Historical plans
and ledgers explain past decisions but are not required to navigate the current
implementation.

## Architecture map

The build flows through these owned seams:

1. [`src/main.cpp`](src/main.cpp) registers and validates N64 CLI options.
2. [`src/build_settings.cpp`](src/build_settings.cpp) selects the big-endian
   MIPS/O64 `n64` target and disables TLS for its single-threaded runtime.
3. [`src/linker.cpp`](src/linker.cpp) reads `N64_INST` only when an explicit
   `-n64-inst` was not supplied, then falls back to `<odin root>/n64` when that
   directory exists. It defaults `-n64-title` to the main package's directory
   name, translates compiler state into a complete `N64PrepareBuildRequest`,
   and calls `n64_prepare_build`.
4. Odin compiles the application and the target-tagged runtime files in
   [`base/runtime`](base/runtime). [`entry_n64.odin`](base/runtime/entry_n64.odin)
   installs the context and exposes the C-ABI `main` required by libdragon.
5. The linker adapter flattens compiled object paths and declared foreign
   libraries into an `N64BuildRequest` without exposing linker entities.
6. [`src/n64_build.cpp`](src/n64_build.cpp) validates the SDK and spawns the
   SDK's tools in the order libdragon's `n64.mk` would: static link, symbols,
   stripping, compression, DragonFS, header configuration, and extended
   metadata. It retains failures and atomically places the completed ROM.

Target selection and option parsing stay in their existing compiler modules.
N64 SDK availability checks, packaging steps, subprocess policy, cleanup, and
ROM placement belong in `src/n64_build.cpp`. General linker code
should contain only translation adapters. Runtime startup and allocation belong
in target-tagged `base/runtime/*_n64.odin` files. Bound C declarations and their
ABI assertions belong in the independent Odin64 repository's `libdragon/` and
`tests/abi/libdragon/`, not this compiler's vendor collection.

CPU `asm` templates for `TargetArch_mips32be` sit beside that flow:

- [`src/asm_tables_mips.cpp`](src/asm_tables_mips.cpp) is the MIPS III
  (VR4300) instruction table: mnemonics, registers, operand types, form rows
  and clobber records. Its header comment is the reference for the jump,
  delay-slot, hazard, `$at` and HI/LO policies.
- [`src/check_asm.cpp`](src/check_asm.cpp) and
  [`src/check_asm_cfg.cpp`](src/check_asm_cfg.cpp) are the generic checker. The
  MIPS table supplies slot ranges and the literal-write policy through its
  optional table hooks.
- `lbAsmGenerate_mips` in [`src/llvm_backend_asm.cpp`](src/llvm_backend_asm.cpp)
  writes the LLVM inline-asm string and constraint list.

The user contract is [`MIPS_ASM.md`](MIPS_ASM.md).

RSP Microcode written as `@(rsp)` asm templates sits beside it, checked in
whatever build compiles it (Odin64's host Microcode generator):

- [`src/asm_tables_rsp.cpp`](src/asm_tables_rsp.cpp) is the RSP table, laid
  out like the MIPS one. Its header comment is the reference for spelling,
  element accessors, vector offsets and the register model.
- [`src/check_asm_rsp.cpp`](src/check_asm_rsp.cpp) holds the RSP-only part of
  a template's check, the encoder, `intrinsics.rsp_template_code` (the encoded
  words), `intrinsics.rsp_template_location` (the declaration), and the
  routine calls: `intrinsics.rsp_template_address` and
  `intrinsics.rsp_template_pins`.

## Interfaces

The external interface is deliberately small:

```text
odin build <package> -target:n64 [N64 options]
```

Applications provide ordinary Odin source and `main :: proc()`. Preserve
option names, `-n64-inst` precedence over `N64_INST`, output naming, retained
intermediate behavior, and atomic placement. Do not require a project Makefile,
C entry point, or new manifest: an SDK description is optional, and without one
the build uses the SDK root's `odin-n64.sdk` or the built-in libdragon one.

The internal N64 module exposes two request/result operations:

```text
n64_prepare_build(N64PrepareBuildRequest) -> N64PrepareBuildResult
n64_package_rom(N64BuildRequest) -> N64BuildResult
```

`N64PrepareBuildRequest` contains already-parsed command, mode, relocation,
linker, and ROM settings. `N64BuildRequest` contains those settings plus the
loaded `N64SdkDescription`, final output paths, compiled object paths, and
flattened foreign libraries. The
module must not read `build_context`, `LinkerData`, or `Entity`. Keep
intermediate names, tool arguments, process details, and cleanup order private
to it.

The architecture regression in
[`tests/n64_build/test_n64_module.py`](tests/n64_build/test_n64_module.py)
guards that boundary.

## SDK validation and environment threat model

Treat the selected SDK root and the parent process environment as inputs, not
authority.

Hard SDK gates are:

- the SDK description parses, declares a linker script and `n64tool`, and
  spells every path absolute;
- every file it requires exists, and the GCC runtime is unique when it names
  `{gcc}`;
- the tools of the steps the build runs are executable, except those
  `-n64-pack` runs;
- it declares an executable `mkdfs` when assets are requested, `n64metadata`
  when metadata is requested, and `ed64romconfig` when a save type, RTC or
  controllers are.

The SDK description is trusted the way `-n64-inst` is: the user picks it with
`-n64-sdk`, or by picking an SDK root that holds `odin-n64.sdk` (through
`-n64-inst`, `N64_INST` or `<odin root>/n64`), and it can name tools and link
inputs outside the SDK root. The files and tools it declares as paths must be
absolute, so the working directory cannot change which of them a build
validates, links or runs
(`test_sdk_description_errors_name_the_file_and_line`). A bare
`linker-script` name and the words of `libraries`, `link-flags` and
`system-libraries` reach ld.lld as written, which finds `-T<name>` in the
working directory before the `-L` directories, as libdragon's `-Tn64.ld` did
before descriptions existed. `-n64-pack` never
stops the declared `n64sym` from being checked
(`test_n64_pack_still_checks_the_declared_n64sym`).

The compiler does not inspect revision, clean-state, recipe-hash or toolchain
version metadata. SDK compatibility is exercised by compilation, packaging
and the ABI/runtime tests.

Each packaging tool is started with `posix_spawn`, the absolute path the
validated SDK description declares (or, for RSP microcode, the LLVM bindir
below), and a fixed
argument vector rather than a shell command. Its
environment drops inherited `PATH`, `SHELL`, every `N64_*` variable and the
variables GCC reads for search paths, its own programs and dependency output
(`CPATH`, `C_INCLUDE_PATH`, `CPLUS_INCLUDE_PATH`, `OBJC_INCLUDE_PATH`,
`LIBRARY_PATH`, `GCC_EXEC_PREFIX`, `COMPILER_PATH`, `DEPENDENCIES_OUTPUT` and
`SUNPRO_DEPENDENCIES`), and supplies a fixed system `PATH` and shell. Only `n64sym` receives `N64_INST`,
set to a relative `n64sym` directory whose `bin` links `llvm-objdump` and
`llvm-addr2line` under the `mips64-elf-` names it looks for. These controls prevent an inherited toolchain prefix or SDK root from
escaping the SDK that was validated.

RSP microcode builds with `clang`, `ld.lld` and `llvm-objcopy` from the bindir
of the LLVM the compiler was built against (`ODIN_LLVM_BINDIR`, which
`build_odin.sh` bakes in from `llvm-config --bindir`). `ODIN_N64_LLVM_BIN`
replaces that directory. It is trusted the way `-n64-inst` is: the user picks
the toolchain with it. It selects only those three tools, never an SDK tool,
and validation requires each to be executable before any build output exists.
A failing tool stops the build before a ROM is placed
(`test_rsp_source_requires_the_llvm_tools` and
`test_failing_llvm_tools_stop_the_build_before_a_rom`).

Preserve these guarantees when adding a tool or setting. A new environment
input needs an explicit trust decision and a regression proving it cannot
override a validated executable or hide a failed stage.

## Intermediates and cleanup guarantees

Every executable build uses one directory beside the requested ROM, named after
it, and reuses it on the next build of the same output:

```text
<rom>.n64-build/
├── odin-n64.elf
├── odin-n64.map
├── odin-n64.elf.sym
├── odin-n64.elf.stripped      # stripped, then compressed in place
├── odin-n64.dfs               # only with -n64-assets
├── odin-n64.z64.tmp           # before final placement
├── n64sym/bin/mips64-elf-{objdump,addr2line} -> the LLVM tools
└── foreign/                   # only when a foreign import names .c or .S sources
    ├── <n>-<name>.o           # the object linked in place of source n
    └── <n>-<name>.{rsp.o,elf,map,text.bin,...}  # RSP microcode steps
```

`n64_package_rom` first compiles foreign `.c` and `.S` sources with the
`$(BUILD_DIR)/%.o` rules of `n64.mk` (see `n64_compile_foreign_sources`), each
from its own directory and numbered so two sources with one file name stay
apart. RSP microcode follows the `rsp%.S` rule's flags but runs the LLVM
fork's `clang`, `ld.lld` with `misc/n64/rsp.lld.ld`, and `llvm-objcopy`
instead of GCC's tools. It then runs the steps of libdragon's `n64.mk` recipe for the
`odin-n64.z64` goal in order: the `ld.lld` link, `n64sym`, a copy and
`llvm-strip -s`, `n64elfcompress -c 1`, `mkdfs` when assets are present,
`n64tool --toc`, `ed64romconfig` and `n64metadata` when metadata is present.
A step whose tool the SDK description leaves out does not run; the link takes
its startup objects, libraries and linker script from the description.
The link passes `ld.lld` the arguments `collect2` gets from `mips64-elf-g++`: the GCC
runtime's `crti.o` and `crtbegin.o` first, `crtend.o` and `crtn.o` last, `-lstdc++ -lm -lc -lgcc`
after the inputs, and `-z max-page-size=4096` so the LOAD segments keep GNU ld's offsets.
The GCC runtime is the `lib/gcc/mips64-elf/<version>` directory of the SDK. Its
archives and libdragon's must be rewritten by `llvm-objcopy` first, because
`ld.lld` rejects GCC's local symbols that follow globals. The other link flags
copy `N64_C_AND_CXX_FLAGS` and `N64_LDFLAGS`, and the defaults
`--category N`, `--regionfree` and `-c 1` copy the recipe's `?=` defaults.
`n64tool --toc` records each input's basename in the ROM, so keep the
`odin-n64.*` names. When a libdragon bump changes those recipe lines, mirror
the change in `src/n64_build.cpp`, whose `n64_libdragon_sdk_description` holds
libdragon's link and tools, and in N64_BUILD.md's copy of it, and compare ELF,
symbol and ROM hashes with a build made by the SDK's own `n64.mk`.

Compiler object and foreign inputs are linked in place. Compiler object paths
are sorted first because their original hash-map order is not stable between
processes. Foreign `.o` and `.a` inputs keep their declared order. Do not
weaken input ordering without comparing ELF, symbol, and ROM hashes. The user's
asset directory and metadata INI are passed to `mkdfs` and `n64metadata` in
place; `n64metadata` resolves companion files against the INI's own directory.

`n64sym` runs `$N64_INST/bin/mips64-elf-objdump` and `mips64-elf-addr2line` through
`popen` without quoting. So `n64sym` runs inside the intermediates directory with
`N64_INST=n64sym`, a relative directory whose `bin` links the LLVM tools under those
names. Its disassembly parser needs the libdragon revision that reads
`llvm-objdump`'s spacing; older revisions find almost no call sites.

After every step succeeds, `rename` places the ROM at the final path. Only
then may successful intermediates be removed. `-keep-temp-files` retains the
directory. Validation failures before the directory exists print direct SDK or
option diagnostics; packaging and placement failures retain the directory and
print its path. Cleanup failures are warnings and name the remaining
directory.

## Runtime, allocators, and callback context

The C-ABI entry procedure creates `default_context()`, installs the N64 heap
allocator, initializes the fixed temporary arena, runs Odin startup, calls the
language entry point, and runs cleanup. The heap allocator delegates to the
pinned C runtime's `malloc`, `realloc`, and `free`, with Odin-side zeroing for
ordinary allocations.

Under `ODIN_NO_CRT` the runtime imports nothing from libc or libdragon: the
`foreign import "system:c"` and `"system:dragon"` declarations sit inside
`when !ODIN_NO_CRT`, the heap calls `__odin_n64_heap_alloc`, `_resize` and
`_free`, output and abort call `__odin_n64_write` and `__odin_n64_abort`,
`os_specific_n64.odin` defines `memcmp` beside `procs.odin`'s `mem*`, unless
`ODIN_N64_EMBEDDER_MEM` (`-define:ODIN_N64_EMBEDDER_MEM=true`) leaves all five to
the embedder and `runtime.memset` lowers to `llvm.memset`, and
`entry_n64.odin` also exports `__odin_n64_main` for an Odin startup, which
cannot name `main`. Keep every change to the default path inside the
`!ODIN_NO_CRT` branches, so that default ROMs stay byte-identical;
[N64_BUILD.md](N64_BUILD.md#builds-without-crt-or-libc) documents the hooks.

The temporary allocator has 256 KiB by default and is configured at compile
time by `N64_TEMP_ARENA_SIZE`. It supports aligned allocation, zeroing,
grow/shrink resize, feature queries, and bulk reset. It does not support
individual frees. Both context allocator fields may be replaced by an
application; tests must keep covering replacement and allocation during
`@(init)`.

`core:mem` is supported on N64 except for its `core:sync`-backed allocators
(`Mutex_Allocator` and `Tracking_Allocator`), which carry `#+build !n64`
because `core:sync` has no N64 futex or thread-identity primitives. Keep those
tags when merging upstream; [tests/n64_core_mem](tests/n64_core_mem) checks
that `core:mem` still type-checks for the target.

N64 is single-threaded and disables TLS. There is no supported mechanism for a
C callback, interrupt, or timer entry to install an Odin context. Do not expose
callback-taking APIs until their context, reentrancy, stack, allocator, and
failure rules have a separate design and hardware validation.

## CPU asm templates

The amd64, arm64 and riscv64 tables are generated from `core:rexcode`. The MIPS
table is hand-written: upstream Odin has no MIPS target, and rexcode's MIPS ISA
has no clobber semantics. It keeps the generated riscv64 table's sections,
enums, `Encoding`/`Clobber` records and `AsmCtx` interface, so a generated
table can replace it without touching the checker or backend.

To add an instruction:

1. Add an `X(ENUM, "spelling")` row to `ASM_MIPS_MNEMONICS` in its group. FPU
   spellings use `_` for `.`.
2. Add one `R(...)` form row per operand shape, adjacent to the mnemonic's
   other rows and in mnemonic order. A row gives the shape, fixed encoding bits
   and mask, feature and `Clobber` record. Add a shape or a `MIPS_C_*` clobber
   macro only when no existing one fits. `init` asserts the ordering and that
   every mnemonic has a form.
3. Use a VR4300 feature (`MIPS_I`, `MIPS_II`, `MIPS_III`, `COP0`, `FPU`,
   `MACRO`) only for instructions the VR4300 implements. Anything else takes
   its LLVM feature (`MIPS4`, `MIPS32`, ...), which keeps it rejected unless
   that feature is enabled.
4. Add an exported proc to [tests/n64_asm/coverage](tests/n64_asm/coverage)
   with the instruction's word in the test's encoding table; the suite reads
   `ASM_MIPS_MNEMONICS` and fails when a mnemonic has no coverage proc. Add
   constraint expectations when it has implicit registers or effects, a case
   to `regress/` if it touches a MIPS-specific trap, and rejected forms to
   `bad_check/` (checker), `bad_features/` (later-ISA) or `bad_backend/`
   (wrong-class literals and pins the generator also rejects). Integer branch forms also run through the test's small
   MIPS interpreter, which checks taken and not-taken results with delay slots.

Preserve these guarantees:

- Every MIPS template clobbers `~{$1}`. LLVM allocates `$at` to operands while
  assembler macros expand through it. `%at` is in the register table, but
  `literal_register_reject_reason_in_body` rejects it everywhere except the
  body of a `#noreorder` template, which is assembled under `.set noat`.
- Pins and clobbers use numeric constraints: pins `{$4}`, `{hi}`, `{lo}`;
  clobbers `~{$8}`, `~{$f4}`, `~{$fcc0}`, `~{hi}`, `~{lo}`. A named GPR
  constraint such as `{$t1}` asserts in LLVM's Mips backend. FPR pins lower
  to `{$f12}`-style constraints.
- Literal registers are written `$$N`/`$$fN`; `$N` is an operand reference.
- Labels are numeric locals (`N:`, `Nb`, `Nf`). Branch targets are template
  labels only.
- A symbol operand is an identifier that resolves to a proc, a global or a
  `foreign` symbol (`asm_entity_is_symbol`), checked with `check_ident` so the
  template's decl depends on it, and recorded once in `AsmTemplate.symbols`.
  Only `AsmTemplateArch_Target` templates on mips32be take one; other arches
  keep the "Only asm parameters or constants" error. It fits `OP_TARGET26`
  (`AsmOperand_JumpTarget`, label or symbol), `la`'s `OP_SYMBOL`, and a memory
  operand only as `[%gp + sym]`. `emit_call` passes each as an `s` input after
  the template's own inputs (`symbol_numbers`), written `$N`, or
  `%gp_rel($N)($$28)` in memory, so the assembler emits `R_MIPS_26`,
  `HI16`/`LO16` or `GPREL16`. `la` is a two-word macro, never a delay-slot
  instruction.
- A `foreign` proc or variable and an Odin definition with its link name are
  one LLVM value in a module (`lb_create_procedure`, `lb_create_global_variable`),
  as the linker makes them across objects; otherwise `-use-single-module`
  renames the later global (`name.1`), or `lb_create_procedure` hands the
  definition the foreign declaration's body-less procedure, and the definition
  goes missing from the link. `link_names/` pins both orders.
- `may_read_all_after` marks a `j` to a symbol and `eret`: the code they
  reach may read any register, so `check_asm_cfg` keeps every tracked register
  live out of their block and reports no dead write before them. A `jal` to a
  symbol is `calls_symbol`: only its own `%ra` write is not dead. Both clobber
  memory and make the template volatile. A `#preserve`d
  MIPS register is defined at entry at 64 bits, so a handler can save the
  interrupted `%ra`, `%hi` and `%lo` with `sd` and restore them before `eret`.
- By default, delay slots belong to the assembler under `.set reorder`, and
  nothing in the table or backend inserts or expects an explicit slot
  instruction. A `#noreorder` template is wrapped in `.set noreorder; .set
  noat` and owns its slots: `check_asm_cfg_build` models them
  (`AsmBlockSlot`, from the table's `delay_slot_flags`) and rejects a missing
  slot, a label on one, a branch in one, and a slot instruction that may
  assemble to more than one word (`delay_slot_multiword_reason`). The default
  output must stay free of `.set` directives. Hazards inside a template are
  not filled; the generator only pads HI/LO hazards that would straddle the
  template boundary, counting a `#noreorder` branch as one word.
- `%ra`, `%hi`, `%lo` and `%fcc0` stay tracked: their writes clobber
  automatically and unproduced reads are errors.
  `implicit_register_writes_are_full_width` makes each implicit write define
  the whole register.
- Slot ranges come from `memory_disp_range` and `immediate_range`, and
  `operand_value_reject_reason` limits `cache` to VR4300 operations.
- The 32-bit GPR slots (`OP_GPR32`) reject 64-bit parameters.
  `literal_register_width_agnostic` exempts literal registers from that check.
- `register_write_needs_clobber` requires a pin or `#clobber` for a literal
  write to an allocatable GPR or FPR. `%ra` is tracked instead, and
  `$zero`, `$k0`, `$k1`, `$gp` and `$sp` are exempt.
- `jalr` reads and writes memory in its clobber record, and
  `destination_must_differ_from_sources` makes the generator emit `=&`
  outputs so `rd` never equals `rs`.
- `#clobber` of a COP0 or COP1-control register lowers to `~{memory}`.
  `pin_reject_reason` makes `odin check` reject pins to those registers and
  to `%fcc0`; the generator keeps the same checks as a backstop.
- Two-operand `div`/`divu`/`ddiv`/`ddivu` are emitted as `div $zero, rs, rt`.
- Feature gating stays: `feature_name_from_form` names no feature for VR4300
  forms and the LLVM feature for later-ISA forms, which the checker rejects
  unless the build or the template enables that feature. A call to a
  feature-enabling template is rejected unless the calling procedure or the
  build enables it too. Upstream's check in `check_call_expr`
  (`src/check_expr.cpp`) enforces that on every arch, so MIPS needs no hook.

Table hooks the generic checker asks for (all optional, SFINAE-detected in
`check_asm.cpp`; a table without one keeps the old behaviour): `register_is_float`
types a literal FPR as `f32`/`f64`; `literal_register_reject_reason` and
`pin_reject_reason` reject wrong-class literals and impossible pins at check
time; `literal_register_reject_reason_in_body` explains `%at`; `delay_slot_flags`
and `delay_slot_multiword_reason` describe `#noreorder` delay slots; `pinned_integer_operand_min_bits`
on the generator widens narrow pinned operands to 32 bits, since LLVM's MIPS
backend asserts on an i8/i16 explicit-register constraint.

## RSP asm templates

An `@(rsp)` template is RSP Microcode. The collector reads the attribute into
`Entity.AsmTemplate.arch` (`src/checker.cpp`) before any table is chosen, and
`check_asm_template_body_from_entity` checks it against `g_asm_rsp` on every
build target. It is never lowered: calling one, or putting one in an asm group,
is an error, and `lb_emit_asm_template_call` asserts it never sees one.
`check_rsp_template_body` runs the shared check, then the RSP-only checks
(no `int`/`uint`/`uintptr` parameter, no `size_of`/`align_of`/`offset_of` of a
type whose layout is the build target's), and, when the template's check
reported nothing on its thread (`thread_error_count`), encodes it: `odin check`
reports every encoder rejection whether or not anything takes the words. It
runs once, under `rsp_template_body_mutex`, with an in-progress flag so a
template whose operands take its own words (directly or through another
template) gets one error instead of a second check.
`intrinsics.rsp_template_code(t)` forces that check and returns the words as a
constant `[]intrinsics.Rsp_Code_Line{word: u32, line: i32}`, laid out in the
build target's byte order, like the slice `#load(path, []T)` makes; for a
template with errors it is an empty constant, so nothing cascades.
`intrinsics.rsp_template_location(t)` is a `runtime.Source_Code_Location`
value: the template's file, the line and column of its name, and its name as
`procedure`; `lb_build_builtin_proc` builds it.

A template calls another `@(rsp)` template, a routine, with `jal (routine)` or
`jal (pkg.routine)`. `rsp_template_routine_operand` (from the shared check's
parenthesised-operand case) makes that operand the routine's address, a
constant the compiler assigns under `rsp_template_body_mutex`: the first
routine named gets `0x0F000000`, the next 4 more, and so on, above IMEM so no
jal reaches code by it. The addresses differ from build to build only in which
routine gets which; one build's jal words and its
`intrinsics.rsp_template_address(t)` (a constant `u32`) always agree, so
Odin64's generator matches each jal to the routine it emits and links it by
label. `intrinsics.rsp_template_pins(t)` is a constant
`[]intrinsics.Rsp_Pin{number: u8, vector: bool}`, one per parameter in
parameter order (results and scratch registers are not parameters), so the
generator knows the registers a routine reads without its source. Like
`rsp_template_code`, it checks the template's body first if the queue has not
(`rsp_template_checked`), since the pins come from that check.
`rsp_check_routine_calls` reports a jal whose operand names no `@(rsp)`
template (at the mnemonic, since a parenthesised constant has a warning at the
operand) and a template that calls itself. Any other instruction's operand
that names a template gets its address, which no 16-bit immediate holds, so
the range check rejects it. The contract (what a routine reads, writes and
gives back, and that it calls no routine itself) is the generator's: the
compiler only names the callee.

The table holds every mnemonic of `core/rexcode/isa/rsp/tablegen/encoding_table.odin`
(one form each, with its bits and mask) except `lwv`, which the RSP does not
implement (LWC2 sub-opcode 0x0a does nothing; `swv` is real and in the table).
Eight, `j`, `jr`, `jalr`, `bltzal`, `bgezal`, `mfc0`, `mtc0` and `break`, are in
the table for whole Microcode only (see below): elsewhere `mnemonic_lookup` hides
them. The table's `jalr` is GNU as's one-operand `jalr rs`, rd = ra (bits
`rs<<21 | 31<<11 | 0x09`); rexcode's two-operand `jalr rd, rs` with another rd has
no table form. A hidden or missing mnemonic fails
the lookup, and `mnemonic_unavailable_reason` says why.

### Whole Microcode

`@(rsp, rsp_origin = A)` makes a template a whole Microcode: code that owns the
RSP rather than a body Odin64's generator wraps, such as rspq's kernel
(libdragon's `rsp_queue.inc`) whose first instruction is at `A`, `0xA4001000`
where libdragon's `rsp.ld` puts `.text`. `asm_template_decl_attribute` reads the
address (a word-aligned 32-bit constant) into the `AttributeContext`, and
`check_asm_template_signature` sets `Entity.AsmTemplate.is_whole_microcode` and
`rsp_origin`; on a CPU template, or outside 0..0xFFFFFFFC, it is an error.
`check_rsp_template_body` and `check_rsp_template_pins` set
`Asm_rsp::whole_microcode` while they read one, under `rsp_template_body_mutex`,
saving and restoring it around nested checks. With it set:

- `mnemonic_lookup` finds `j`, `jr`, `jalr`, `bltzal`, `bgezal`, `mfc0`, `mtc0` and
  `break`, and
  `register_lookup` finds `%sp`; `register_write_reject_reason` lets the template
  write `gp` and `ra`.
- `j .label` and `jal .label` (SH_JUMP, `OP_LABEL26`) encode the label's address
  `A + 4*index`, of which a jump keeps the low 28 bits as GNU as does, and
  `addiu rt, rs, .label` (SH_I_LO, `OP_LABEL_LO16`) its low 16 bits, GNU as's
  `li rt, %lo(label)`. Outside whole Microcode `rsp_check_whole_microcode_forms`
  rejects the `addiu` form and `rsp_check_routine_calls` the `jal` one.
- `bgezal %zero, .label` (GNU as's `bal`) and `bltzal` branch PC-relatively and
  write `ra`, as `beq`'s forms do (SH_BR1 and, to another template's label,
  SH_BR1_ADDR). Code that runs from an address other than its `rsp_origin`, as
  libdragon's Opus FFT overlays do from the IMDCT's overlay slot, calls its own
  routines this way, since `jal` encodes an absolute address.
- Whole Microcode reaches another one, as an rdpq overlay reaches rspq's kernel:
  `(t).label` or `(pkg.t).label` is the constant address `t`'s `rsp_origin + 4*index`
  of `.label` (`rsp_template_label_operand`, which checks `t` first if the queue has
  not), and `(t)` is `t`'s `rsp_origin` (`rsp_template_routine_operand`). Either
  names whole Microcode only, from whole Microcode only; naming a routine there is an
  error, since Odin64's generator places it. With them or any constant address,
  `j`/`jal` (SH_CALL, whose `OP_CALL26` in whole Microcode is an address up to
  0xFFFFFFFC) keep its low 28 bits, and `beq`, `bne`, `blez`, `bgtz`, `bltz`, `bgez`
  (SH_BR2_ADDR/SH_BR1_ADDR, `OP_ADDR16`) encode `(address - slot) / 4`, the slot
  being `rsp_origin + 4*(index + 1)`, as GNU as and ld encode a branch to an absolute
  symbol; the encoder rejects an unaligned address or one beyond a branch's reach.
  `tests/rsp_templates/gnu/cross_template.S` is `valid.cross_overlay` for GNU as,
  which `test_cross_template_matches_gnu_as` diffs when libdragon's `mips64-elf-as`
  is found. golden.odin's `CROSS_GNU` holds GNU as's words, which
  `test_cross_template_constant_is_gnu_as_words` finds in the n64 IR of `valid/`, so
  a MIPS-only LLVM, as CI's, checks them too. A literal address in a branch is
  matched to ld's encoding of an absolute symbol (`--defsym`): GNU as itself
  rejects a literal branch target out of a REL addend's range, or resolves it
  against the section.
- `jalr %t9` (rsph264_inter.S's `jalr dcfunc`) jumps to the register's address and
  writes `ra`; like `jal`, it links (`SideEffectFlag_CALL`), so the CFG falls
  through after its delay slot.
- `mfc0`/`mtc0 rt, N` take the CP0 register number 0..15 (`OP_CP0`, bits 15..11),
  and `break` takes an optional code 0..1023 (`OP_CODE10`, bits 25..16).
- `check_asm_cfg_build` models delay slots as for `#noreorder`
  (`Asm_rsp::delay_slot_flags`), lets a label mark a slot (rspq's
  `j rspq_overlay_check` shares its slot with `rspq_switch_highpri`) while still
  checking the slot's instruction as a slot, and roots
  reachability at every label, since the kernel enters its commands through `jr`
  to addresses in its command table. `-vet` does not require its labels to be
  referenced, for the same reason.

`intrinsics.rsp_template_label_offset(t, "name")` is the constant byte offset of
`.name` from the first instruction of whole Microcode `t`, from the label indices
`rsp_template_encode` records in `RspTemplateState.label_words`, so Odin code can
lay out data that names code, such as rspq's `(fn - _start) >> 2` command table;
the name may be spelled `"name"` or `".name"`. Whole Microcode is not a routine:
`jal (t)` from another template and `rsp_template_address(t)` are errors.
The compiler emits no ELF and no data: a host generator takes the words from
`rsp_template_code` and writes the sections libdragon's build expects. The golden
program's `whole_forms` diffs every form against rexcode (jalr's in `h264_ops`), and `bad/` holds each
rejection.

Where rexcode's form is wider than the hardware, the table follows the
hardware: `ltv`/`stv` take only `%v00`, `%v08`, `%v16` or `%v24` (the RSP uses
`vt & ~7`), `vsar` is `vsar %vNN, %acc_hi|%acc_md|%acc_lo` (element 8, 9 or 10,
vs = vt = 0; the golden program builds it with rexcode's `inst_vsar_acc`).
`vmov` takes a destination lane like the other single-lane ops, and so does
rexcode's `vmov` form: `vmov vd, de, vt, element`, the lane in the vs field.
Every single-lane op (`vrcp`, `vrcpl`, `vrcph`, `vmov`, `vrsq`, `vrsql`, `vrsqh`)
writes its destination lane there as 8|lane, as rsp.inc and GNU as do (the RSP
reads only the low three bits), so the golden program gives rexcode `de` as
8+lane. `.r0`-`.r7` in either slot instead writes field N verbatim, as GNU as's
four-operand `vmov vd, de, vt, element` may (rsph264_intra.S's `vmov $v04,4, v_l3,8`
and `vmov v_ul_u,0, $v00,0` are `vmov %v04.r4, %v13.e0` and `vmov %v08.r0, %v00.r0`).
On the destination, `.rN` is vs = N, the lane `.eN` writes with bit 3 clear (ares
reads `vs & 7`). On the source, `.rN` is element field N, which is not lane N: ares's
vmov reads lane `de` of vt's VU element pattern N (`vt(e)`), so `.r0` reads vt's lane
`de`, while vrcp, vrsq and their L/H forms read lane `N & 7`. `.eN` and `.rN` encode
disjoint fields, so each word has one spelling. `lpv`, `luv`, `spv` and `suv` take
`.e0`-`.e15`, element field N: rsp.inc's lane accessors stop at `.e7`, and
rsph264_intra.S writes `luv $v01,15, 0,s0`, `luv %v01.e15, [%s0]` here.
rexcode's printer writes these as GNU as's numeric forms
(`vmov $v08, 0, $v00, 0`, `luv $v01, 15, 0, s0`, `jalr ra, t9`). `jalr %ra` is
rejected: rs = rd is UNPREDICTABLE, and GNU as rejects `jalr $31`.
`tests/rsp_templates/gnu/h264_ops.S` holds rsph264's lines for GNU as (and lpv, spv
and suv lines with elements 8-15), which
`test_h264_ops_match_gnu_as` diffs against `valid.h264_ops` (golden.odin's
`H264_OPS_GNU`). `tests/rsp_templates/gnu/single_lane.S` is `valid.single_lane` for GNU
as with libdragon's rsp.inc, diffed when libdragon's toolchain is found; golden.odin's
`SINGLE_LANE_GNU` holds its words, which the n64 IR of `valid/` is checked against.
MPEG-1's ops are rsp.inc's: `vmulq vd, vs, vt.e`, `vmacq vd` (vs, vt and the
element 0), and `vrndp`/`vrndn vd, vt.e` with vs 0, which rexcode has as one
mnemonic each, and `vrndp16`/`vrndn16`, the same with vs 1 (vt pre-shifted by
16), as two more. Their masks fix the fields rsp.inc writes as constants, so
rexcode's decoder rejects a word with other values there. rsp.inc's `vt.eN` form of the rounding ops encodes element 0
whatever N is, so `gnu/mpeg1_ops.S` and rsp_mpeg1.S name it as `vt, e(N)`, and
rexcode's printer writes it as `vt, N`; golden.odin's `MPEG1_OPS_GNU` holds the
words of `valid.mpeg1_ops`.
The golden program in
[tests/rsp_templates/golden](tests/rsp_templates/golden) encodes every form
through both the table and `core:rexcode/isa/rsp`, and fails when a rexcode
mnemonic is neither diffed nor in its `REJECTED` set, so a mnemonic rexcode
adds must be added to one of them.

`#unroll for v[, i] in X { ... }` in an `@(rsp)` body (`AsmUnroll`, parsed by
`parse_asm_unroll`) is expanded by `rsp_expand_unrolls` before the shared
check, so the check, the CFG and the encoder see a flat body. `X` is a constant
range, a constant fixed array of integers, or a register group
(`{%v10..=%v14}`, `{%t3, %t5}`). A slice is rejected with upstream's
`#unroll for` message and a hint to write `[?]T{...}`. Each iteration is a clone
of the body (always, so no two iterations share nodes) with an integer variable
replaced by a literal wherever it names a value, and a register variable (`%r`,
`%r.e0` or bare `r` as an operand) replaced by the iteration's register.
A register group may hold any register the table names, so a body can step
the `ltv`/`stv` group registers (`{%v00, %v08}`), the COP2 control registers
(`{%vco, %vcc, %vce}`) or the vector register of a single-lane op or `vsar`
(`%r.e3`, `vsar %r, %acc_hi`); the table's lane, group and displacement checks
run on each iteration's instruction (golden `unroll_operand_forms`, bad
`unrolled_operand_errors`).
`rsp_unroll_each_child` lists the children walked: every expression and type
kind, but not a selector's field, a compound literal's `field =` name,
`offset_of`'s field, or the inside of struct, union, enum, bit_field and
procedure types. The walk is an AST rewrite rather than a per-iteration scope
because the shared operand check resolves names in the template's parameter
scope and its parent itself (`check_asm_instruction_operand`), so a scope would
need changes in upstream-owned code. Clones keep their tokens, so errors and
`Rsp_Code_Line.line` are the body's lines. Labels inside an unrolled body are
rejected. A CPU template's `#unroll for` is an error in
`check_asm_template_body`, and `-build-mode:rsp-asm` rejects it in
`rsp_collect_instructions`.

The parser change that `{%a, %b}` register groups needed is in upstream-owned
`src/parser.cpp` (`parse_asm_operand`) and is worth upstreaming: before it,
`{%a, %b}` dropped `%a`, and `{%a %b}` without a comma is now a syntax error.

`core:odin/parser` (upstream-owned) reads template bodies the same way, since
tools such as Odin64's verify checks parse every source file with it:
`ast.Asm_Unroll` is `#unroll for`, a memory operand is upstream's flat term
list (`ast.Asm_Memory_Term`, from odin-lang/Odin 654b3a889, which core:odin had
not followed), `%t0 << 2` is an operand, a register's end includes its accessor
(`%v01.q0`), `{%a %b}` is a syntax error, and an identifier followed by `+` or
`-` is a MIPS `symbol ± offset` operand (`ast.Binary_Expr`, fork PR #107). All
but `#unroll for` and `symbol ± offset` are worth upstreaming.
`tests/core/odin/test_asm_templates.odin` parses every file in
[tests/rsp_templates](tests/rsp_templates) and [tests/n64_asm](tests/n64_asm)
with it, so a fixture that uses new template syntax fails there until the
library follows; when the compiler's template syntax changes
(`parse_asm_operand` and its callers in `src/parser.cpp`), mirror it in
`core/odin/parser/parser.odin` in the same PR.

Most of the expansion's size is its rejections, each with a test in
[tests/rsp_templates/bad](tests/rsp_templates/bad), and the child walk;
the expansion itself is short.

Preserve these guarantees:

- Shared checker code reads `asm_check_arch()` and `asm_check_pointer_bits()`
  (`src/check_asm_cfg.cpp`), never `build_context.metrics` directly. The
  dispatch sets both from the template's table, so an arm64 or amd64 host's
  rules (`#pre`/`#post`, `>>` scales, lane syntax, x86 def widths) never apply
  to an `@(rsp)` template, and its pointer parameters are 32 bits wide.
- Nothing the host decides changes a template's words: target-sized types are
  rejected (and given 32 bits in `check_asm_operand_bit_width`, so no host adds
  a width error), and so is measuring a type whose layout is the target's,
  including through a constant the template names.
- Every parameter is pinned, to a GPR or a vector register (`#simd[8]i16`);
  a COP2 control register or accumulator slice is never a pin. Pinned inputs may
  be written (`input_parameters_are_writable`); no write needs a `#clobber`.
- A pinned name spelled as a register, `%colour` or `%colour.e3`, is its pinned
  register (`rsp_expand_pinned_registers`, after the `#unroll for` expansion):
  that is how a vector parameter takes a lane or VU element, which a bare name
  can't carry. A bare name in a slot that needs a lane is reported.
- `gp` and `ra` are never written or pinned and `sp` is not a register name.
- Outside whole Microcode, branches take template labels only; the table has no jump, CP0 or `break`
  form, and its one call, `jal`, takes another `@(rsp)` template. The instruction after a branch is its delay slot; nothing is
  inserted.
- Def-before-use, delay-slot structure and VU effects stay in Odin64's
  generator check.
- An `#unroll for` iterates over constants that fit in an i64; its count is
  computed before any iteration, is at most 1024, and the template's
  `#unroll for`s expand to at most 1024 instructions in all (IMEM's words),
  reported at the outermost `#unroll for`, with an iteration that expands to no
  instruction counting as one. A loop variable can't take the name of a
  parameter, a scratch register (`[word: u32 = %t2]`, compared by name because
  the specs are declared after the expansion), an RSP register, the other
  variable of the same `#unroll for` or an enclosing one's. A parameter or a
  register variable in an `#unroll for`'s bounds is reported as such.

Table hooks only the RSP table has: `table_arch`, `table_pointer_bits`,
`memory_disp_scale`, `input_parameters_are_writable`,
`unpinned_parameter_reason`, `register_write_reject_reason`,
`register_accepts_flag`, `register_flag_reject_reason`,
`register_missing_flag_reason` (a single-lane operand with no lane, reported by
the check for every occurrence), `memory_base_reject_reason` (a COP2 register as
a memory base) and `mnemonic_unavailable_reason`.

## Setup defaults

[Odin64's toolchain.lock.toml](https://github.com/soft-circles/Odin64/blob/main/toolchain.lock.toml)
records the default Odin/LLVM, libdragon and runner revisions used for setup.
The compiler has no duplicate SDK pin constants or lock-drift gate; the one
copy is the LLVM fork tarball that
[n64_llvm_fork.yml](.github/workflows/n64_llvm_fork.yml) pins (see below). When changing
those defaults, review affected bindings and run compiler and C/Odin ABI tests
with the selected installation. Keep historical test evidence unchanged.

## Validation layers

[tests/n64_validate.py](tests/n64_validate.py) runs compiler-owned checks only.
Use `--list` to inspect stages and `--artifacts <parent>` for unique retained
logs. It never builds LLVM or installs dependencies.
Build Odin separately using an explicit compatible `LLVM_CONFIG`.

### Quick: no SDK or emulator required

```sh
python3 tests/n64_validate.py quick
```

Checks cover local documentation links, validation contracts, module
boundaries, public options/failures, SDK-validator behavior and compilation of
[tests/n64_runtime](tests/n64_runtime), [tests/n64_core_mem](tests/n64_core_mem) and the
[crtless](tests/n64_build/crtless) app with and without `ODIN_N64_EMBEDDER_MEM`.
The "CPU asm templates" stage runs
[tests/n64_asm/test_n64_asm.py](tests/n64_asm/test_n64_asm.py). With any LLVM it
checks the LLVM IR asm strings and constraints, checker and generator
rejections, target-feature diagnostics and the known-bug reproductions.
Instruction words are read from ELF32 objects, which only the MIPS O64 LLVM
fork writes. With stock LLVM, which writes an ELF64 n64-ABI object, the object
tests skip with "compiler emits ELF64: not the MIPS O64 LLVM fork". This
covers the encodings, the branch interpreter, delay slots, labels and the
`ext` encodings in the target-feature tests. When `N64_INST`,
`MIPS_O64_OBJDUMP` or `N64_REQUIRE_O64_FORK=1` is set, or in full mode, an
ELF64 object fails these tests instead of skipping them. The "RSP asm
templates" stage runs
[tests/rsp_templates/test_rsp_templates.py](tests/rsp_templates/test_rsp_templates.py):
checker rejections and acceptance on hosts and the N64, and a golden diff of
every RSP form against `core:rexcode/isa/rsp`. The "asm
template ROM probe" stage type-checks [tests/n64_asm/rom](tests/n64_asm/rom).
No project-local binding is required. The "generic asm-template checker" stage
runs [tests/asm_check/test_asm_check.py](tests/asm_check/test_asm_check.py) for
amd64, arm64 and riscv64, and skips each target the compiler's LLVM cannot
emit. The "float abs lowering" stage runs
[tests/n64_float_abs/test_float_abs.py](tests/n64_float_abs/test_float_abs.py),
which builds and runs a host program: with a Mips-only LLVM, set `HOST_ODIN` to
a host-capable build of the same revision.

CI runs quick mode twice. [ci.yml](.github/workflows/ci.yml) builds Odin with
stock LLVM, so the compiler stays buildable without the fork, and the O64-only
stages skip there.
[n64_llvm_fork.yml](.github/workflows/n64_llvm_fork.yml) runs on every PR
into `n64`. It builds Odin against the prebuilt MIPS O64 LLVM fork and sets
`N64_REQUIRE_O64_FORK=1`, so the encoding tests, pointer sign extension, large
aggregates and the `-o:speed` bounds-check stages must run and pass. The
objdump cross-check still skips there (no SDK objdump), and the RSP template
acceptance tests and the generic asm-template checker skip the hosts whose backend the fork does not build (it builds
MIPS and X86); the stock-LLVM run covers those. It downloads the tarball from a release of the
private soft-circles/Odin64 repository with the `ODIN64_LLVM_READ_TOKEN`
repository secret (read-only Contents access to Odin64) and checks a pinned
SHA-256. The release tag, asset key and SHA-256 follow Odin64's
`toolchain.lock.toml` `[llvm]` commit; bump them with that pin. GitHub passes
no secrets to PRs from forks, so those skip the job with a notice and get only
the stock-LLVM run. Elsewhere, a run that has to download the tarball (no
cached copy) fails when the secret or release is missing.

The pointer sign-extension, large aggregate argument and optimized
bounds-check stages read machine code that only the O64 fork generates: stock
LLVM lowers `-target:n64` with 64-bit pointers, so its assembly says nothing
about the N64 build. Their tests call `require_o64_fork` from
[tests/n64_validation/o64_fork.py](tests/n64_validation/o64_fork.py), which
skips them with stock LLVM, as in CI, and fails under the same conditions as
the asm object tests.

### Full: compiler SDK and runtime checks

```sh
N64_INST=/absolute/sdk ARES_TEST=/absolute/ares-test \\
  python3 tests/n64_validate.py full
```

Missing tools fail instead of skipping. Full mode repeats quick checks, validates
the SDK, runs public build/packaging tests, the Odin/GCC differential, linked O64
ABI ROM, and standalone runtime lifecycle. It then builds the asm template ROM
and runs [tests/n64_asm/rom.test.js](tests/n64_asm/rom.test.js), which checks
cache writeback/invalidate, a call into generated code, a call after rewriting
that code in place, which fails if the I-cache is not invalidated, its negative
control and CP0 Count. Fixture logs are retained on failure.
Runner provisioning is documented in [tests/o64_abi](tests/o64_abi).

The separate [Odin64 driver](https://github.com/soft-circles/Odin64#verify)
owns Linux/AMD64/container and runner-source gates, the LLVM/GCC differential,
binding ABI, console lifecycle, and canonical tracer/Pong/DFS goldens. It rebuilds
Odin only, records new hashes, and is not release or hardware certification.
The compiler CI must remain usable without that repository.

## Scope boundaries

Compiler ownership includes N64 target selection, runtime, packaging and generic
O64 regressions. Bindings, games, assets, engine API, goldens and cross-repository
qualification belong to Odin64. LLVM backend changes belong to the independent
LLVM fork. Record all repository states separately for coordinated changes and
preserve unrelated work. Reuse compatible builds; an integration task is not
implicit permission to recompile LLVM.
