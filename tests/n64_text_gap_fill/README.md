# A gap the ROM link fills

Run `python3 tests/n64_text_gap_fill/test_text_gap_fill.py` from the compiler checkout with `N64_INST` naming a
libdragon SDK; `ODIN` selects the compiler under test, and the fork's `ld.lld` comes from `ODIN_N64_LLVM_BIN` or
`LLVM_CONFIG`. Quick validation skips it.

[`gap.ld`](gap.ld) is `n64_embedder.ld` with a gap after `_start` that ends at `0x80001000`, marked as
[N64_BUILD.md](../../N64_BUILD.md#a-gap-the-link-fills) describes. The fixture builds with [`gap.sdk`](gap.sdk) and
`-keep-temp-files`, and the test reads the second link's map to check that:

- the gap still ends at `0x80001000`, sections from the code after it fill it, and none of the sections left there
  would still fit;
- every section in the gap sat between `__odin_n64_fill_from` and `__odin_n64_fill_to` in the first link's map, kept
  as `odin-n64.first.map`;
- a script without `__odin_n64_fill`, `n64_embedder.ld`, links once and writes no `odin-n64.ld` or
  `odin-n64.first.map`;
- a script that marks two gaps fails the build;
- a gap whose end moves with what fills it, `. = . + 0x200;`, fails the build.
