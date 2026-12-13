# Building Nintendo 64 ROMs with Odin

This Odin branch compiles an ordinary Odin package directly into a big-endian
Nintendo 64 `.z64` ROM:

```sh
odin build . -target:n64
```

The application supplies `main :: proc()`. The compiler supplies the N64 entry
bridge and runtime, then drives the selected libdragon SDK to link and package
the ROM. Projects do not need a C entry point, Makefile, or manifest.

For the narrow raw libdragon API, see
[Odin64's project-local binding](https://github.com/soft-circles/Odin64/blob/main/libdragon/README.md). Maintainers should
also read [`N64_MAINTAINERS.md`](N64_MAINTAINERS.md).

For separate checked RSP queue commands, see [Handwritten RSP assembly](RSP_ASSEMBLY.md).
For `asm` templates in CPU code, see [CPU asm templates](MIPS_ASM.md).

## Supported hosts

The integrated executable-ROM pipeline requires a POSIX host. It spawns the
SDK's own tools directly and needs no host build tools such as make.

| Host | ROM builds | Release-validation status |
| --- | --- | --- |
| macOS on Apple Silicon | Supported | Validated build host |
| macOS on Intel | Supported by the POSIX build path | Not part of the current release matrix |
| Linux on AMD64 | Supported | Authoritative full and headless environment |
| Linux on ARM64 | Supported by the POSIX build path | Native headless execution is not qualified |
| Windows | Not supported for integrated `.z64` builds | Use a supported POSIX host |

Object, assembly, and LLVM IR output can still be requested for the N64 target
without running the ROM packager. Executable builds are the supported
project-facing path described here.

## Build this Odin compiler

The N64 target is developed on this repository's `n64` branch. An upstream
Odin release or nightly does not contain this branch's N64 target and is not a
substitute for building this checkout.

First install the ordinary Odin source-build prerequisites described by the
[Odin installation guide](https://odin-lang.org/docs/install/). The N64 target
also requires the matching MIPS O64 LLVM fork. Reuse a compatible existing LLVM installation when available. Only if no such
installation exists, build the pinned LLVM revision used by Odin64's lock:

```sh
git clone https://github.com/soft-circles/llvm-project.git llvm-project
git -C llvm-project checkout --detach ff570ff21ae6f2b1343084273d8bc3ad3a3d3cf4

cmake -S llvm-project/llvm -B llvm-build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DLLVM_ENABLE_PROJECTS=clang \
  -DLLVM_TARGETS_TO_BUILD=Mips \
  -DLLVM_ENABLE_ASSERTIONS=ON
cmake --build llvm-build --target llvm-config clang
```

Then build this Odin checkout from its repository root, selecting the
`llvm-config` produced above:

```sh
LLVM_CONFIG=/absolute/path/to/llvm-build/bin/llvm-config \
  ./build_odin.sh release
./odin version
```

The build script supports LLVM 17 through 22, but release reproduction uses
the exact fork revision above. If `build_odin.sh` reports that no supported
`llvm-config` was found, check the absolute `LLVM_CONFIG` path rather than
falling back to an unrelated host LLVM installation. The resulting `./odin`
binary is the compiler used by the commands below.

## Install the libdragon SDK

The setup example uses libdragon revision
`c79a52b42ac790e06e797aede43914dd8754cd5f` as a default. Odin checks that the
selected SDK contains the files and executable tools that its
[SDK description](#sdk-descriptions) requires. Other revisions and local changes are allowed; build errors
and the ABI/runtime tests expose compatibility problems. SDK version metadata
are not required. Odin does not read the SDK's `n64.mk`; it runs the same
packaging steps itself, as libdragon's SDK description declares them.

1. Install the libdragon GCC toolchain by following the official
   [installation guide](https://github.com/DragonMinded/libdragon/wiki/Installing-libdragon)
   or using the official
   [toolchain release](https://github.com/DragonMinded/libdragon/releases/tag/toolchain-continuous-prerelease).
   Choose an installation directory and export it as `N64_INST`.
2. Check out the default libdragon source revision and install its library and
   host tools into that same directory:

   ```sh
   git clone https://github.com/DragonMinded/libdragon.git libdragon
   git -C libdragon checkout --detach c79a52b42ac790e06e797aede43914dd8754cd5f
   export N64_INST=/absolute/path/to/n64_toolchain
   (cd libdragon && make install tools-install)
   ```

   Building the toolchain from source is also supported by the pinned
   checkout's `tools/build-toolchain.sh`; follow the upstream installation
   guide for its host prerequisites.
3. The upstream `./build.sh` also builds the complete libdragon example suite; that
   is optional for Odin and may download additional example assets.
4. Rewrite the SDK's archives and objects for `ld.lld`, which rejects the local
   symbols GCC places after globals:

   ```sh
   find "$N64_INST/mips64-elf/lib" "$N64_INST/lib/gcc/mips64-elf" \
     \( -name '*.a' -o -name '*.o' \) -exec llvm-objcopy {} \;
   ```

   Rewrite a prebuilt foreign `.o` or `.a` made by GCC the same way. Odin links
   the ROM with the LLVM fork's `ld.lld`, compiles foreign C with its `clang` and
   runs `n64sym` on its `llvm-objdump` and `llvm-addr2line`, so the build needs
   no `mips64-elf-` tool from the SDK. It still needs the SDK's newlib, libstdc++
   and the GCC runtime in `lib/gcc/mips64-elf/<version>`.

Select the installed SDK for subsequent builds in either of these ways:

```sh
export N64_INST=/absolute/path/to/n64_toolchain
odin build . -target:n64
```

```sh
odin build . -target:n64 \
  -n64-inst:/absolute/path/to/n64_toolchain
```

`-n64-inst` takes precedence over `N64_INST`. When neither is set, Odin uses
the `n64` directory in its root (`ODIN_ROOT`, or the directory that holds the
`odin` executable) if that directory exists, so an SDK installed or linked
there needs no configuration. Odin does not download or update the SDK.

## SDK descriptions

An SDK description declares what an SDK supplies to a ROM build: the files it
requires, the startup objects, libraries and linker script of the link, and the
tool each packaging step runs. `-n64-sdk:<file>` names one. Without it Odin uses
the SDK root's `odin-n64.sdk` when that file exists, and otherwise its built-in
description of libdragon, which declares libdragon as `n64.mk` links and
packages a ROM:

```text
require {sdk}/mips64-elf/lib/libdragon.a {sdk}/mips64-elf/lib/libdragonsys.a {sdk}/mips64-elf/lib/n64.ld
require {sdk}/mips64-elf/lib/libc.a {sdk}/mips64-elf/lib/libm.a {sdk}/mips64-elf/lib/libstdc++.a
startup {gcc}/crti.o {gcc}/crtbegin.o
library-dir {gcc} {sdk}/mips64-elf/lib
libraries -ldragon -lm -ldragonsys
linker-script n64.ld
link-flags --gc-sections --wrap __do_global_ctors -z max-page-size=4096
system-libraries -lstdc++ -lm -lc -lgcc
finish {gcc}/crtend.o {gcc}/crtn.o
sdk-library c m dragon dragonsys
tool n64sym {sdk}/bin/n64sym
tool n64elfcompress {sdk}/bin/n64elfcompress
tool mkdfs {sdk}/bin/mkdfs
tool n64tool {sdk}/bin/n64tool
tool ed64romconfig {sdk}/bin/ed64romconfig
tool n64metadata {sdk}/bin/n64metadata
rom-files {sdk}/mips64-elf/include .version
```

Each line is a key and its whitespace-separated words; a line starting with
`#` is a comment. In each word `{sdk}` is the SDK root, `{dir}` the directory
that holds the description and `{gcc}` the SDK's single
`lib/gcc/mips64-elf/<version>` directory, which must exist only when a word
names it. Words cannot contain spaces, but the paths that placeholders stand
for can. Every word of `require`, `startup`, `finish`, `library-dir`, a
`tool`'s path and `rom-files`'s directory must be an absolute path once
expanded, so start it with `/`, `{sdk}`, `{dir}` or `{gcc}`; so must a
`linker-script` with a directory. ld.lld finds a `linker-script` without one,
as it does `-T<name>`: in the working directory first, then in the
`library-dir` directories. Words of `libraries`, `link-flags` and
`system-libraries` reach ld.lld as written.

| Key | Words | Meaning |
| --- | --- | --- |
| `require` | paths | Files that must exist before the build starts |
| `startup` | paths | Link inputs before the Odin objects, such as crt0 |
| `library-dir` | paths | `-L` directories |
| `libraries` | words | After the Odin and foreign objects |
| `linker-script` | one path | Passed as `-T<path>`; required, once |
| `link-flags` | words | After the linker script |
| `system-libraries` | words | After `-extra-linker-flags` and the foreign imports' flags |
| `finish` | paths | Link inputs last |
| `sdk-library` | names | `foreign import "system:<name>"` libraries the link already names |
| `tool` | step, path | The tool of a packaging step, or `cc` and `c++`, which compile foreign sources |
| `rom-files` | directory, suffix | Files with the suffix in the directory, appended to `n64tool`'s inputs |
| `dso-linker-script` | one path | The linker script of `-n64-dso` modules, such as libdragon's `dso.ld` |

ld.lld links `-EB -o <elf>`, then `startup`, `library-dir`, the objects,
`libraries`, `linker-script`, `link-flags`, the map, `-extra-linker-flags`,
`system-libraries` and `finish`, in that order. The packaging steps run in a
fixed order: `n64sym`, then llvm-strip, `n64elfcompress`, `mkdfs`, `n64tool`,
`ed64romconfig` and `n64metadata`, each with the arguments `n64.mk` gives it.
`n64tool` writes the ROM, so a description must declare it. A step whose tool
the description leaves out does not run, and the options that need it
(`-n64-assets` for `mkdfs`, `-n64-metadata` for `n64metadata`, and
`-n64-save-type`, `-n64-rtc` and `-n64-controllers` for `ed64romconfig`) are
rejected. `-n64-pack` runs `n64elfcompress`, `mkdfs`, `n64tool` and
`ed64romconfig` in place of the declared tools, so a description still declares
each step it wants to run.

The N64 runtime imports `system:c` for `write`, `abort`, `malloc`, `realloc`
and `free`, and `system:dragon` for `debug_init_emulog`, so an SDK supplies
those symbols and its description declares at least `sdk-library c dragon`.
Foreign C and assembly sources still compile against the SDK's
`mips64-elf/include`, and the packaging steps keep `n64.mk`'s arguments.

### Builds without crt or libc

With `-no-crt`, the N64 runtime imports nothing from libc or libdragon, and a
description that names no `startup`, `finish`, `libraries` or
`system-libraries` links a ROM from Odin objects alone: no crt objects and no
`-lc`, `-lm`, `-lgcc` or `-lstdc++`. The runtime then defines `memcpy`,
`memmove`, `memset`, `bzero` and `memcmp` itself, and the embedder defines these
C-ABI hooks, in Odin or otherwise:

| Symbol | Signature | Contract |
| --- | --- | --- |
| `__odin_n64_write` | `proc "c" (data: rawptr, size: int) -> int` | Writes runtime output such as panic messages; returns the bytes written |
| `__odin_n64_abort` | `proc "c" () -> !` | Stops after a panic or failed assertion |
| `__odin_n64_heap_alloc` | `proc "c" (size: int) -> rawptr` | `malloc`'s contract; the runtime zeroes what it needs zeroed |
| `__odin_n64_heap_resize` | `proc "c" (ptr: rawptr, size: int) -> rawptr` | `realloc`'s contract |
| `__odin_n64_heap_free` | `proc "c" (ptr: rawptr)` | `free`'s contract |

The runtime's `memcpy`, `memmove`, `memset`, `bzero` and `memcmp` are byte
loops in the runtime's plain `.text`. An embedder that wants faster ones, or
wants to choose the section they link in, builds with
`-define:ODIN_N64_EMBEDDER_MEM=true`. The runtime then defines none of the five,
and the embedder defines all of them with these C signatures, in Odin or
otherwise:

| Symbol | Signature |
| --- | --- |
| `memcpy` | `proc "c" (dst, src: rawptr, n: int) -> rawptr` |
| `memmove` | `proc "c" (dst, src: rawptr, n: int) -> rawptr` |
| `memset` | `proc "c" (ptr: rawptr, val: i32, n: int) -> rawptr` |
| `bzero` | `proc "c" (ptr: rawptr, n: int)` |
| `memcmp` | `proc "c" (a, b: rawptr, n: int) -> i32` |

Without the define, an Odin procedure with one of these link names fails the
build as a non-unique link name. LLVM turns some copy and fill loops into calls
to `memcpy` and `memset`, but not inside a procedure with that link name, so
an embedder's `memcpy` or `memset` written as such a loop does not call itself,
while its `memmove` or `bzero` written as one may call its `memcpy` or
`memset`. A `-n64-dso` module gets the define too, so it defines none of the
five and imports them from the main ROM, which exports them as it exports the
rest of the runtime's symbols.
The runtime declares none of the five by its link name, so a `"naked"` export
whose body is an `asm` template can define one. The define changes nothing
without `-no-crt`. The crtless example below
defines the five behind the define, and the full validation layer runs it both
ways.

The startup is the embedder's too: the description's linker script names the
entry, which sets COP0 Status and `$gp` and zeroes `.sbss` and `.bss`, as
libdragon's `entrypoint.S` does, then calls `__odin_n64_main`, a C-ABI
`proc "c" () -> i32` that the runtime exports under `-no-crt`. It runs the
[runtime contract](#runtime-contract)'s steps as `main` does. Odin reserves the
link name `main`, and an `asm` template that names `main` binds to the
package's Odin `main`, which takes a context pointer, so Odin startup code calls
`__odin_n64_main` instead.
[tests/n64_build/crtless](tests/n64_build/crtless) is a complete example: its
description, its linker script, and an app that defines `_start` and the hooks
in Odin. `-no-entry-point` stays refused for executables. Without `-no-crt`
the runtime imports from libc and libdragon as above.

### A gap the link fills

A linker script that must leave a gap, such as alignment padding that puts hot
code at a fixed instruction-cache index, can have the link fill it with code.
Four assignments mark it:

```ld
__odin_n64_fill = .;
. = . + ((0x6d0 - ABSOLUTE(.)) & 0x3fff);
__odin_n64_fill_end = .;
/* ... */
__odin_n64_fill_from = .;
*(.text.*)
__odin_n64_fill_to = .;
```

When the script contains `__odin_n64_fill = .;`, ld.lld links once as written.
The compiler then takes the input sections the first map places between
`__odin_n64_fill_from` and `__odin_n64_fill_to`, largest first, and keeps each
one that still fits between `__odin_n64_fill` and `__odin_n64_fill_end` after
its alignment. A section whose name more than one input file uses, or whose name
holds a quote or a control character, stays where it is. It writes a copy of the
script, `odin-n64.ld` in the build directory, that names each chosen section in
a quoted pattern with its glob characters escaped, which ld.lld matches
exactly, after `__odin_n64_fill = .;`,
keeps the first map as `odin-n64.first.map`, and links again with the copy.

The build fails when the script holds `__odin_n64_fill = .;` more than once,
when the second link moves `__odin_n64_fill_end`, or when it does not place a
chosen section where the first map left room for it. So the end of the gap must
not depend on what precedes it, as an alignment does not; nothing may sit
between `__odin_n64_fill` and `__odin_n64_fill_end`; and the marks must come
before every rule that would take the chosen sections. A section moved this way
loses a `KEEP` it had, so the sections between `__odin_n64_fill_from` and
`__odin_n64_fill_to` should take none. The copy sits in the build directory,
where a relative `INCLUDE` in the script would no longer resolve.

## Visible quickstart

The canonical visible quickstart is [Odin64 Pong](https://github.com/soft-circles/Odin64/tree/main/examples/pong).
Bindings and application examples are owned by that independent repository, not
Odin's vendor collection. Follow its collection-mapped build instructions.

For a new package outside the repository, the minimum shape is:

```text
my_game/
└── main.odin
```

```odin
package my_game

main :: proc() {
}
```

From inside `my_game`, run:

```sh
odin build . -target:n64
```

Without `-out`, the ROM is named after the package directory and gains a
`.z64` extension. In this example the result is `my_game.z64`. An explicit
extensionless output also gains the extension:

```sh
odin build . -target:n64 -out:demo
# Produces demo.z64.
```

## Project-local libraries

Odin64 owns display/input/debug examples and the raw libdragon package.
Its applications import `odin64:libdragon` and supply an explicit
`-collection:odin64=/absolute/path/to/Odin64` mapping to build, check, doc,
and editor invocations. Odin itself does not install this project package.

## ROM configuration options

N64-specific options are valid only with `-target:n64`. Unless noted otherwise,
they apply only to executable ROM output.

| Option | Accepted value | Default when omitted |
| --- | --- | --- |
| `-n64-inst:<directory>` | Existing installed SDK root | `N64_INST`, then `<odin root>/n64` if that directory exists |
| `-n64-title:<title>` | 1–20 printable ASCII characters | Main package directory name, sanitized and truncated to 20 characters; `Odin N64` if empty |
| `-n64-region:<letter>` | One ASCII letter, case-insensitive | No fixed region code; libdragon's region-free header remains enabled |
| `-n64-save-type:<type>` | One save type listed below | No declared save hardware (`none`) |
| `-n64-rtc` | Flag with no value | RTC declaration disabled |
| `-n64-controllers:<list>` | 1–4 semicolon-separated declarations | No controller hints in the advanced homebrew header |
| `-n64-assets:<directory>` | Existing directory | No DragonFS image is added |
| `-n64-metadata:<file>` | Existing INI file | No extended metadata is added |
| `-n64-pack:<executable>` | Existing executable, run as `<executable> --n64-tool <tool> <arguments>` in place of the SDK's `mkdfs`, `n64tool`, `ed64romconfig` and `n64elfcompress` | The SDK's own tools run, and it must provide them |
| `-n64-cflags:<flags>` | Compiler flags, split on whitespace | Foreign `.c`, `.cpp` and `.S` sources get only the SDK's flags |
| `-n64-dso:<name>=<sources>` | A `.dso` path under `-n64-assets`, then comma-separated `.c`, `.cpp` or VR4300 `.S` sources; repeatable | No DSO modules are built |
| `-out:<path>` | Output file path, with optional `.z64` suffix | Package-directory name plus `.z64` |

Valid save types are `none`, `eeprom4k`, `eeprom16k`, `sram256k`,
`sram768k`, `sram1m`, and `flashram`. The N64 header format cannot combine
`-n64-rtc` with either EEPROM type.

Controller ports use semicolons because one controller declaration can contain
commas:

```sh
odin build . -target:n64 \
  -n64-controllers:"n64,pak=rumble;none;mouse;gamecube"
```

Accepted declarations are `n64`, `n64,pak=rumble`,
`n64,pak=controller`, `n64,pak=transfer`, `none`, `mouse`, `vru`,
`gamecube`, `randnetkeyboard`, and `gamecubekeyboard`. One to four entries are
allowed; omitted ports remain unspecified.

The integrated executable pipeline also rejects these combinations:

- commands other than `odin build`;
- static-library or dynamic-library output;
- LTO;
- relocation modes other than `-reloc-mode:static`;
- `-no-entry-point`;
- `-linker`;
- `-print-linker-flags` (use `-show-system-calls` instead);
- foreign inputs other than static `.o` and `.a` files and `.c` and `.S`
  sources, except the built-in `c`, `m`, `dragon`, and `dragonsys` libraries.

`-extra-linker-flags` and the extra linker flags attached to a foreign import
are appended to the `ld.lld` link command. They are split on whitespace with no
shell quoting. A `-Wl,` word such as `-extra-linker-flags:"-Wl,--wrap=malloc"`
is split at its commas into `ld.lld` arguments; any other word passes as is.

Object, assembly, and LLVM IR build modes do not run libdragon packaging and
therefore do not accept ROM configuration options.

## Foreign C and assembly sources

A foreign import on `-target:n64` may name `.c`, `.cpp` and `.S` sources as well as
objects. Paths resolve against the importing file, as object paths do:

```odin
foreign import probe {"probe.c", "rsp_probe.S"}
```

The build compiles each source with the flags of libdragon's `n64.mk` rules,
then links the object in the source's place. A `.c` file gets the LLVM fork's
`clang` and `N64_CFLAGS`, targeting `mips3` with the `o64` ABI and GCC's `stdint.h`
types, so `int32_t` stays `long`, and at GCC's `-G 8`, so C and Odin agree on
which globals are reached through `$gp` (see [Runtime contract](#runtime-contract)).
A `.S` file whose name starts with `rsp` is RSP microcode: the LLVM fork's `clang` assembles it, `ld.lld` links it with
`misc/n64/rsp.lld.ld`, a copy of libdragon's `rsp.ld`, and `llvm-objcopy` turns its `.text`, `.data` and
`.meta` sections into `<name>_text_start` and the other symbols that
`DEFINE_RSP_UCODE(<name>)` expects. These tools come from the bindir of the
LLVM the compiler was built against, or from the directory
`ODIN_N64_LLVM_BIN` names. Any other `.S` file is VR4300 assembly
and gets `clang` with `N64_ASFLAGS`. Each compile runs in the source's directory, so
`#include "..."` and `__FILE__` see the paths `n64.mk` would give them.

An SDK description can compile sources with the SDK's own compilers instead:
`tool cc <path>` compiles `.c` and VR4300 `.S` sources, and `tool c++ <path>`
compiles `.cpp` sources, for example with `{sdk}/bin/mips64-elf-gcc` and
`{sdk}/bin/mips64-elf-g++`. They get `n64.mk`'s `N64_CFLAGS`, `N64_CXXFLAGS` and
`N64_ASFLAGS` exactly, `-march=vr4300` and `-ftrapping-math` included, then
`-n64-cflags`. `llvm-objcopy` then rewrites each object, because ld.lld rejects
the symbol table GNU as writes. RSP microcode still builds with the LLVM fork's
tools. A `.cpp` source needs a description that declares `tool c++`; without
`tool cc`, `.c` and `.S` sources get `clang` as above.

`-n64-cflags` appends flags to every source of the build, for example
warnings, include directories or defines:

```sh
odin build . -target:n64 -n64-cflags:"-Wall -Wextra -Werror -DPROBE_FAULT=1"
```

Like `-extra-linker-flags`, the value is split on whitespace with no shell
quoting. Sources are compiled on every build; there is no dependency tracking.
`odin check -target:n64` accepts `.c` imports without compiling them.

## Full configured build

A project containing its own `assets/` directory and `metadata.ini` can build with:

```sh
odin build . -target:n64 -out:game.z64 \
  -n64-title:"My Game" \
  -n64-region:E \
  -n64-save-type:none \
  -n64-controllers:"n64;none;none;none" \
  -n64-assets:assets \
  -n64-metadata:metadata.ini
```

See the [Odin64 DragonFS example](https://github.com/soft-circles/Odin64/tree/main/examples/dragonfs)
for a complete application with its project collection mapping.

Omit any setting the project does not need. The example deliberately omits
`-n64-rtc`, so RTC remains disabled.

## Embed raw assets with DragonFS

Place raw files below one directory:

```text
my_game/
├── main.odin
└── assets/
    ├── message.txt
    └── levels/
        └── level01.dat
```

Build with:

```sh
odin build . -target:n64 -n64-assets:assets
```

Odin requires the SDK's `mkdfs` tool only when this option is present. It
converts the complete directory into one DragonFS image and embeds it in the
ROM. Runtime filesystem access is a project concern; the
[Odin64 DragonFS example](https://github.com/soft-circles/Odin64/tree/main/examples/dragonfs)
shows checked mount/open/read/close behavior.

### DSO modules

`-n64-dso:<name>=<source>[,<source>...]` builds a libdragon DSO module, as
`n64.mk`'s `%.dso`, `%.externs` and `%.msym` rules do, into the `-n64-assets`
directory before `mkdfs` packs it:

```sh
odin build . -target:n64 -n64-assets:filesystem \
  -n64-dso:overlay1.dso=overlay1.c -n64-dso:overlay2.dso=overlay2.c
```

Each module's sources compile like foreign sources, `.c` and `.cpp` with
`-G 0 -DN64_DSO` added. ld.lld links them with `n64.mk`'s `N64_DSOLDFLAGS` and
the description's `dso-linker-script`, taking `--omagic` for GNU ld's
`--nmagic` so the module has the single load segment `n64dso` needs. `n64dso`
writes `<name>` and `n64sym` writes `<name>.sym` beside it. `n64dso-extern`
then lists the symbols the modules import, the ROM links with that list as a
linker script, and `n64dso-msym` writes the ROM's symbol table for them, which
`n64tool` packs after the DragonFS image. `n64dso-msym` runs the SDK's
`bin/mips64-elf-readelf`, so it gets the SDK root as `N64_INST`. The option
needs `-n64-assets`, a `dso-linker-script` and the `n64dso`, `n64dso-extern`,
`n64dso-msym` and `n64sym` tools.

A source that is a directory is an Odin package, and the module's only source:

```sh
odin build . -target:n64 -n64-sdk:dso.sdk -n64-assets:filesystem \
  -n64-dso:actor.dso=overlays/actor
```

Odin builds the package with a second run of itself, with
`-build-mode:obj -no-entry-point -n64-no-small-data -ignore-unused-defineables`
and those of this command's flags that shape the module's code or what the
checker accepts, so the module builds as it would inside the program:
`-collection`, `-define`, `-o`, `-debug`, `-no-crt`, `-disable-assert`,
`-no-bounds-check`, `-source-code-locations`, `-obfuscate-source-code-locations`,
the `-vet` flags, `-strict-style`, `-disallow-do`, `-warnings-as-errors`,
`-ignore-warnings`, `-use-single-module` and the others that
`n64_note_dso_odin_flag` in `src/main.cpp` lists. Flags that name this build's
outputs, target or link, such as `-out`, `-reloc-mode` and
`-extra-linker-flags`, stay with this build. It then links the module's objects
as above. `-n64-no-small-data`
is GCC's `-G 0`: the module has no `.sdata` or `.sbss` and reaches nothing
through `$gp`, which belongs to the ROM. Each module carries its own copy of the
runtime, whose `@(init)` and `@(fini)` procedures do not run; an exported
`proc "c"` sets `context = runtime.default_context()` before it allocates. A
build without an entry point has no default temporary arena, so the module's
`context.temp_allocator` fails allocations; the ROM keeps the only arena. The
module imports the heap and output symbols from the ROM: libc's `malloc`,
`realloc`, `free`, `write`, `memcpy`, `memmove` and `memset` and libdragon's
`debug_init_emulog`, or with `-no-crt` the `__odin_n64_*` hooks, and defines its
own `mem*` procedures. [tests/n64_build/overlay](tests/n64_build/overlay) builds
one with `-no-crt` and loads it through a small DragonFS reader and DSO loader of
its own.

## Add extended metadata

Odin passes the existing libdragon INI format to `n64metadata`; it does not
define another metadata format.

```ini
[meta]
name = My Odin Game
author = Example Author
release-date = 2026-09-01
num-players = 1
short-desc = An N64 game written in Odin.

[meta.es]
name = Mi Juego Odin
short-desc = Un juego de N64 escrito en Odin.
```

```sh
odin build . -target:n64 -n64-metadata:metadata.ini
```

Localized `[meta.*]`, `[boxart.*]`, and `[cartart.*]` sections are preserved.
References in `meta.screenshots`, `meta.long-desc`, and the `front`, `back`,
`top`, `bottom`, `left`, and `right` art fields are resolved relative to the
INI file. Odin stages only the first path component needed by each safe,
relative reference. Absolute paths and references containing `.` or `..` path
components are not staged. Keep every referenced companion present beside the
INI and use `-keep-temp-files` to inspect what was selected.

## Runtime contract

Before application initialization, the N64 runtime:

1. creates the Odin context;
2. installs the libdragon-backed heap allocator as `context.allocator`;
3. initializes a fixed temporary arena and installs it as
   `context.temp_allocator`;
4. runs dynamic global initialization and `@(init)` procedures;
5. calls the application's ordinary `main`;
6. runs `@(fini)` cleanup if `main` returns.

The default temporary arena is 256 KiB. Change its compile-time capacity with
an Odin define:

```sh
odin build . -target:n64 -define:N64_TEMP_ARENA_SIZE=524288
```

The value must be greater than zero. Temporary allocations are zeroed by
default, support aligned grow/shrink resize, and are reclaimed together with
`free_all`; individual frees are not supported. Reclaiming memory, by `free_all`
or at the end of a temp guard, leaves its bytes as they were: the allocation
that reuses them zeroes them unless it asks for `.Alloc_Non_Zeroed`. Both context allocators are
ordinary replaceable Odin allocator values.

Odin code reaches globals of 8 bytes or less through `$gp`, as libdragon's GCC
does with its default `-G 8`: they live in `.sdata` and `.sbss`, which
libdragon's `n64.ld` places within 32 KiB of `_gp`, and a read is one
`lw v0, %gp_rel(sym)(gp)`. A global with its own `link_section` other than
`.sdata` or `.sbss`, a larger one and a zero-sized one keep `%hi`/`%lo`.
`$gp` must hold `_gp` before any Odin code runs, as libdragon's `entrypoint.S`
ensures. Boot code that sets it from Odin declares `_gp` zero-sized
(`_gp: [0]u8`), since the address of a small `_gp` would itself be read through
`$gp`. A foreign global of 8 bytes or less is reached the same way, so the C
side must place it in small data, as GCC and clang do at `-G 8`; one placed
farther from `_gp` fails the link with a `R_MIPS_GPREL16` overflow.

`-no-rtti` drops the type info table, which a release ROM rarely needs. Unlike
on other targets, `-target:n64 -no-rtti` keeps `any`, typeid constants and
their comparisons, `switch v in a`, `a.(T)`, and `for x in Enum`, which reads a
constant array of the enum's values. `type_info_of`, `typeid_of` and
`mem.any_to_bytes` are refused, since each needs the table. The range of an
enum or a `bit_set` of one, and typeid constants, now also build under
`-no-rtti` on freestanding targets and `-bedrock`, where `any` stays refused.

The current runtime is single-threaded and has no TLS runtime. Callback,
interrupt, timer, thread, and TLS context propagation are not supported.

## CPU asm templates

Odin `asm` templates compile for the N64 CPU on `-target:n64` and
`-target:freestanding_mips32be`. They accept the VR4300 (MIPS III) instruction
set, including COP0, `cache`, TLB, HI/LO and the COP1 FPU:

```odin
dcache_hit_wb_inv_line :: asm(p: rawptr) { cache 0x15, [p] }
read_cp0_count         :: asm() -> (r: u32) { mfc0 r, %c0_count }
```

The contract, detailed in [CPU asm templates](MIPS_ASM.md), is:

- Registers use ABI names (`%t0`, `%a1`), FPR names (`%f12`), COP0 names
  (`%c0_status`) and `%hi`, `%lo`, `%fcc0`. FPR names fill FPU slots and pin
  `f32`/`f64` parameters. `%at` is reserved for the assembler, except as a
  scratch in the body of a `#noreorder` template.
- FPU mnemonics spell `.` as `_`: `add_s`, `cvt_d_w`, `c_olt_d`.
- Write branches without a delay-slot instruction; the assembler fills each
  slot with a `nop`. A `#noreorder` template fills its own slots instead.
  Branch and jump targets are template labels only.
- CP0 and HI/LO hazards inside a template are not filled. Write their `nop`s
  explicitly. The generator pads HI/LO hazards that would straddle the
  template boundary.
- A write to a literal GPR or FPR needs a pin or `#clobber`, and an input
  parameter may be written only when it is tied to an output. COP0 access,
  `cache` and `jalr` make a template volatile with a memory clobber.
- 32-bit instructions such as `addu`, `sll` and `mtc0` take parameters of at
  most 32 bits. Use the `d` forms for 64-bit values.
- MIPS IV, MIPS32 and later instructions, out-of-range immediates and
  displacements, `cache` operations the VR4300 lacks, wrong register classes
  and impossible pins are compile errors, and `odin check` reports them all.

## Load and debug a ROM

For ordinary development, use a current emulator with accurate N64 homebrew
support, such as [Ares](https://ares-emu.net/) or
[Gopher64](https://github.com/gopher64/gopher64). Enable Ares homebrew mode.
Open the generated `.z64` using the emulator's normal load-ROM action.

For hardware, copy the `.z64` to a compatible flash cartridge or use that
cartridge's loader. Libdragon documents examples including 64drive,
EverDrive64, and SummerCart64. Emulator convenience is not release evidence:
this project qualifies releases separately with the pinned Ubuntu/AMD64
headless runner, a recorded upstream Ares build, and Analogue3D/SummerCart64.

`debug_init_emulog` plus `debugf` sends EMUX-compatible debug output. Emulator
logs and compatible cartridge loaders can display it. For packaging diagnosis,
run:

```sh
odin build . -target:n64 \
  -keep-temp-files \
  -show-system-calls
```

Odin prints the intermediates directory as
`Retained N64 build intermediates: <path>`. It sits beside the ROM and is named
after it, for example `game.n64-build/` for `game.z64`. It contains the ELF,
map, symbol file, compressed stripped ELF, and the DFS image when assets are
present. With `-show-system-calls`, Odin prints each packaging tool's command
line as it runs it. Successful builds remove the directory unless
`-keep-temp-files` is present. Failed packaging stages are retained automatically. The final ROM is
renamed into place only after packaging succeeds, so a failed build does not
replace an existing output.

## Diagnostics and next actions

| Diagnostic | What to do next |
| --- | --- |
| `N64 SDK is not configured` | Set `N64_INST`, pass `-n64-inst:<directory>`, or install the SDK at `<odin root>/n64`. |
| `missing required file` or `missing required executable tool` | Install the missing SDK component or select the complete SDK root. |
| `-n64-assets requires ... mkdfs` | Install the libdragon host tools into the selected SDK. |
| `-n64-pack must name an executable` | Point `-n64-pack` at an executable file. |
| `-n64-metadata requires ... n64metadata` | Install the libdragon host tools into the selected SDK. |
| RTC cannot be used with EEPROM | Remove `-n64-rtc` or choose a non-EEPROM save type. |
| Invalid controller list | Use 1–4 semicolon-separated declarations; keep attachment commas inside one declaration. |
| `N64 packaging step '<step>' failed` | Read the tool's own error above it, then inspect the automatically retained intermediates directory. Metadata companion paths resolve against the INI's own directory. |
| ROM builds but shows no useful output | Start from the Pong or DFS sample, enable EMUX logging, and verify display initialization/get/show ordering. |

Quote whole path-valued arguments and controller lists when the shell requires
it. Source, SDK, asset, metadata, output, and intermediates paths containing
spaces are supported.

## Current limitations

- Integrated executable builds require a supported POSIX host.
- Only static executable ROM packaging is supported; LTO and a custom linker
  path are not.
- `odin run -target:n64` and `odin test -target:n64` are not implemented.
- The runtime does not support threads, TLS, or callback-context installation.
- Odin validates and drives the SDK but does not install or update it.
- Asset conversion beyond raw DragonFS directory packaging remains an external
  project concern.
- CPU `asm` templates do not fill CP0 or HI/LO hazards inside a template.
  Only a `#noreorder` template can put a useful instruction in a branch delay
  slot or name `%at`.

## Canonical samples and evidence

After building the compiler, contributors can run the portable N64 confidence
suite without an SDK or emulator:

```sh
python3 tests/n64_validate.py quick
```

The compiler-only full suite additionally exercises public ROM builds,
O64 interop, the [standalone runtime probe](tests/n64_runtime), the
[CPU asm template ROM](tests/n64_asm/rom), the [bit_field ROM](tests/n64_bit_field) and the
[`core:math` acos/asin ROM](tests/n64_math_acos):

```sh
N64_INST=/absolute/sdk ARES_TEST=/absolute/ares-test python3 tests/n64_validate.py full
```

Its ROMs build with `-no-crt` on [tests/n64_embedder](tests/n64_embedder), so
the SDK needs libdragon's tools, headers, `n64.mk`, `rsp.ld` and `dso.ld` but
not its libraries, newlib, libgcc or crt objects.
It requires explicit tools and never builds LLVM. Cross-repository qualification,
binding ABI checks, and canonical framebuffer goldens belong to
[Odin64 validation](https://github.com/soft-circles/Odin64#verify).
See [validation layers](N64_MAINTAINERS.md#validation-layers),
[public-build tests](tests/n64_build) and [compiler ABI tests](tests/o64_abi).
