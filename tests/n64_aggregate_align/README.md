# Aggregate alignment

Run `python3 tests/n64_aggregate_align/test_aggregate_align.py` from the compiler checkout. The test needs a built
Odin compiler and Python, but no SDK or emulator. `ODIN` selects the compiler under test.

An aggregate that O64 passes through a pointer, returns through `sret` or copies from a just-written temporary keeps
the alignment of its type:

- an Odin-convention indirect parameter and the `sret` pointer carry `align N`;
- a load or store of the type raises its access alignment as far as the address's known alignment allows;
- a copy of an aggregate from a just-written local or `sret` temporary uses the type's alignment, so the VR4300 gets
  `ld`/`sd` rather than `lw`/`sw` pairs or a `memmove` call;
- a whole-written local of narrow fields, transmuted to wider words and stored into a buffer, is stored in those words,
  not field by field (a particle pair costs three `sd`, not twelve `sb` and six `sh`);
- `intrinsics.mem_copy` on typed pointers and `copy` on slices keep the element alignment.

The test reads the fixture's LLVM IR at `-o:speed`, so it runs with stock LLVM too.
