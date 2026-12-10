# Procedures in their own sections

Run `python3 tests/n64_function_sections/test_function_sections.py` from the compiler checkout.
The test needs a built Odin compiler and Python, but no SDK or emulator. `ODIN`
selects the compiler under test.

The ROM link passes `--gc-sections`, which drops a section only when nothing
references it. `-target:n64` compiles with LLVM's `-function-sections`, which LLVM's
C API cannot set, so the compiler sets it through LLVM's C++ `TargetOptions` on
macOS and Linux; Windows builds of the compiler link the C API alone and keep one
`.text`. Each procedure gets `.text.<link name>` and its jump tables
`.rodata.<link name>`: a jump table in the shared `.rodata` would keep its procedure
alive. A procedure nothing calls, such as an unused `core:math` or 128-bit division
routine, then leaves the ROM. The fixture builds at `-o:speed` and checks that:

- two exported procedures land in `.text.called` and `.text.unused`;
- the jump table of a `switch` lands in `.rodata.dispatch`;
- a procedure with its own `link_section` keeps it;
- `-target:freestanding_mips32be` keeps one `.text` section.
