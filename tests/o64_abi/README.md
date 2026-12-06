# MIPS O64 baseline verification

These tests exercise the compiler and ROM behavior used by the Odin N64 work.
`interop/Makefile` runs `validate_sdk.py` before compiling either object to
check required SDK files and executable tools. It accepts different SDK
revisions and local changes without version metadata or recipe hashes. The
interop ROM links its objects with its own `start.S` and
[n64_embedder.ld](../n64_embedder/n64_embedder.ld) and logs through the ISViewer,
so it needs no libdragon library, newlib, libgcc or crt object; `n64.mk` still
compiles the C side and packages the ROM.

## Regression gates

From the Odin64 workspace, run the LLVM differential through its driver.
From this Odin repository, use:

```sh
python3 tests/o64_abi/differential.py
N64_INST=/path/to/n64_toolchain make -C tests/o64_abi/interop clean all check
```

The historical expected summaries are 49/49 argument locations, 43/43 LLVM/GCC execution
differentials, 22/22 focused Odin/GCC leaf probes plus 8/8 call-state probes
(19/19 and 7/7 before the probes for structs wider than the argument registers),
and 23/23 linked Odin/GCC probes. The Milestone 0 accepted ROM, linked
with libdragon as the interop ROM was then, had SHA-256:

```text
824dbf5772b3e08348d0a57e410b143447350e36d6826968beba3d35e3179d6f
```

Milestone 1 fixed ordinary integer constant lowering on big-endian targets,
which intentionally changed bytes in the rebuilt Odin object without changing
the 23/23 ABI result. The clean post-fix baseline ROM SHA-256 is:

```text
d42a9772d84f81a0935fda616b9ca00aa850bfda4a82a0c9e74a3100aeee47e1
```

## Exact libdragon binding gate

Binding layout and transport gates moved to
[Odin64 tests/abi/libdragon](https://github.com/soft-circles/Odin64/tree/main/tests/abi/libdragon).
They are not required for standalone compiler validation.

## Headless ROM gate

Use `ares-test` from `HailToDodongo/ares-64` commit
`09008b610a16c375f793d0e124a366227bc4839c`. On Ubuntu/AMD64, after building
that revision's `linux-headless` preset, run from the Odin repository root:

```sh
/path/to/ares-test tests/o64_abi/interop/baseline.test.js \
  tests/o64_abi/interop/interop.z64 --timeout 30
```

The JavaScript enables homebrew mode before loading the ROM, waits at most 10
emulated seconds for the unique `PASS: Odin O64 ABI 23/23` sentinel, rejects a
failure sentinel, and relies on the runner's 30-second wall-clock watchdog.

### Apple Silicon through Linux/AMD64 Docker emulation

Native macOS and Linux/ARM64 headless execution are not supported by this gate.
Build the pinned runner and label its source revision:

```sh
git clone --recursive https://github.com/HailToDodongo/ares-64.git /tmp/odin-ares-64
git -C /tmp/odin-ares-64 checkout --detach 09008b610a16c375f793d0e124a366227bc4839c
git -C /tmp/odin-ares-64 submodule update --init --recursive
docker build --platform linux/amd64 --target ares-builder \
  --label org.opencontainers.image.revision=09008b610a16c375f793d0e124a366227bc4839c \
  -t odin-ares-test:09008b610a /tmp/odin-ares-64
```

Then, from the Odin repository root, expose only the fixture directory and keep
the mount read-only:

```sh
docker run --rm --platform linux/amd64 \
  --mount type=bind,src="$PWD/tests/o64_abi/interop",dst=/fixture,readonly \
  odin-ares-test:09008b610a /opt/ares-test/ares-test \
  /fixture/baseline.test.js /fixture/interop.z64 --timeout 30
```

Verify the image pin independently with:

```sh
docker image inspect odin-ares-test:09008b610a \
  --format '{{index .Config.Labels "org.opencontainers.image.revision"}}'
```
