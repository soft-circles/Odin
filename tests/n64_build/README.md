# Integrated N64 build tests

See [`N64_BUILD.md`](../../N64_BUILD.md) for the project-facing build guide.
This file documents the compiler's automated regression coverage.

This directory tests the integrated N64 build path, including ROM
configuration, extended metadata, and raw DFS assets, only through its public
CLI:

```sh
python3 tests/n64_build/test_n64_build.py
```

For normal contributor confidence, use the repository-level orchestrator:

```sh
python3 tests/n64_validate.py quick
```

The focused command above remains available when this stage fails. With
`N64_VALIDATION_MODE=full` it exits non-zero when any test skipped.

The SDK description tests run the stub tools against an SDK that owns its
startup, linker script and packaging tools, pin each description diagnostic, and
check that N64_BUILD.md's copy of libdragon's description runs the built-in one's
commands.
The dependency export test checks that `-export-dependencies:json` names, beside the
files a build read, the paths `#exists` and `#load ... or_else` found missing and the
files its foreign imports name, leaving out `system:` libraries.
The SDK discovery tests cover required files/tools, against fixture SDKs of empty
files, and custom SDKs with absent,
unrecognized or locally modified version metadata. A stub link driver that
exits with an error proves the compiler reaches packaging and preserves its
failure. The end-to-end
tests use `N64_INST` when it is set, otherwise they use
`~/n64_toolchain` when that directory exists. They build crt-less, with
`-no-crt` and [`n64_embedder.sdk`](../n64_embedder/n64_embedder.sdk), and each
app imports the [`n64_embedder`](../n64_embedder) package, so the SDK needs its
packaging tools and headers but no libdragon, newlib, libgcc or crt objects. Set `ODIN` to select a compiler
binary other than the repository's `odin` executable.

The end-to-end runtime probe test deliberately puts the source, SDK alias, output,
and retained intermediates beneath paths containing spaces. It builds the
existing Odin-only runtime probe with a single `odin build . -target:n64` invocation,
checks the requested `.z64` and ROM byte order, and verifies that
`-keep-temp-files` retained the link and packaging intermediates.
When `ARES_TEST` names a compatible `ares-test` executable, the same test also
runs the generated runtime probe ROM through the pinned headless script and checks its
ordered startup/allocator/cleanup sentinels.
An additional link test supplies both a prebuilt foreign object and archive and
checks that the integrated path carries them into the ROM's static link.
Foreign-source tests build a package that imports a `.c` file, a VR4300 `.S`
file, an RSP `.S` file and two `probe.c` files from different directories. They
check that `-n64-cflags` reaches the compile, that the RSP section symbols link,
that a failing compile fails the build and keeps the intermediates, that a
successful build without `-keep-temp-files` removes them, and that an LLVM bindir
without `clang`, or without `llvm-objcopy` for RSP microcode, is rejected. One
builds that package with an SDK at `<odin root>/n64` that holds no
`mips64-elf-` tool and with `N64_INST` unset. A check-only test confirms the checker
accepts `.c` imports on `-target:n64` and still rejects them on the host.
Further end-to-end tests check that `-extra-linker-flags` reaches the link, that
an SDK directory whose own name contains spaces packages the same ROM, and that
the ROM title defaults to the package directory name.
Two `-n64-pack` tests check that the named executable runs in place of
the SDK's mkdfs, n64tool, ed64romconfig and n64elfcompress, which the SDK then
need not hold, and that a non-executable one is rejected.
The `-n64-place` tests check that the pack gets the first link's map and the
linker script, that the second link uses the script it writes, and that a pack
that fails, or none at all, fails the build.
The [canonical option table](../../N64_BUILD.md#rom-configuration-options) and
[maintainer intermediates contract](../../N64_MAINTAINERS.md#intermediates-and-cleanup-guarantees)
own the behavior exercised here.
The `-n64-dso` tests check that an Odin package module's second compiler run
gets the parent's code and vet flags: with `-source-code-locations:filename` its
objects hold no absolute path, and under `-vet -warnings-as-errors` a vet
violation in the module fails the build before anything links. `n64dso` runs in
the intermediates directory with the module ELF's relative path, because it
stores that path in the module. The full layer of `tests/n64_validate.py` also
builds and runs the [crtless](crtless) and [overlay](overlay) ROM fixtures,
the crtless one both with the runtime's `mem*` procedures and with
`-define:ODIN_N64_EMBEDDER_MEM=true`, which takes the app's.
