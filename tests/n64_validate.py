#!/usr/bin/env python3
"""Run compiler-owned N64 checks; cross-repository integration lives in Odin64."""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field

ODIN_ROOT = Path(__file__).resolve().parents[1]
PYTHON = sys.executable
EMBEDDER_FLAGS = ("-no-crt", "-n64-sdk:tests/n64_embedder/n64_embedder.sdk")

@dataclass(frozen=True)
class Stage:
    name: str
    command: tuple[str, ...]
    cwd: Path = ODIN_ROOT
    environment: dict[str, str] = field(default_factory=dict)

def quick_stages(artifacts: Path = Path("/artifacts")) -> list[Stage]:
    environment = {"N64_VALIDATION_MODE": "quick", "ODIN": str(ODIN_ROOT / "odin")}
    runtime_objects = str(artifacts / "runtime-obj")
    crtless_objects = str(artifacts / "crtless-obj")
    crtless_mem_objects = str(artifacts / "crtless-mem-obj")
    return [
        Stage("documentation links", (PYTHON, "tests/n64_validation/check_documentation_links.py")),
        Stage("validation contract", (PYTHON, "tests/n64_validation/test_validation_contract.py")),
        Stage("N64 build-module boundary", (PYTHON, "tests/n64_build/test_n64_module.py")),
        Stage("N64 public options and failure paths", (PYTHON, "tests/n64_build/test_n64_build.py"), environment=environment),
        Stage("SDK validator unit tests", (PYTHON, "tests/o64_abi/test_validate_sdk.py")),
        Stage("pointer sign extension at -o:speed", (PYTHON, "tests/n64_pointer_sext/test_pointer_sext.py"), environment=environment),
        Stage("large aggregate arguments", (PYTHON, "tests/n64_large_aggregate/test_large_aggregate.py"), environment=environment),
        Stage("parameters passed by value", (PYTHON, "tests/n64_by_value_params/test_by_value_params.py"), environment=environment),
        Stage("aggregate alignment", (PYTHON, "tests/n64_aggregate_align/test_aggregate_align.py"), environment=environment),
        Stage("matrix multiply-add lowering", (PYTHON, "tests/n64_mul_add/test_mul_add.py"), environment=environment),
        Stage("float min/max lowering", (PYTHON, "tests/n64_float_min_max/test_float_min_max.py"), environment=environment),
        Stage("small data through $gp", (PYTHON, "tests/n64_gp_small_data/test_gp_small_data.py"), environment=environment),
        Stage("procedures in their own sections", (PYTHON, "tests/n64_function_sections/test_function_sections.py"), environment=environment),
        Stage("procedure order across files", (PYTHON, "tests/n64_proc_order/test_proc_order.py"), environment=environment),
        Stage("float abs lowering", (PYTHON, "tests/n64_float_abs/test_float_abs.py"), environment=environment),
        Stage("bounds-check elision safety", (PYTHON, "tests/n64_bounds_check/test_bounds_check.py"), environment=environment),
        Stage("-no-rtti code generation", (PYTHON, "tests/n64_no_rtti/test_no_rtti.py"), environment=environment),
        Stage("RSP artifact CLI", (PYTHON, "tests/rsp_asm/test_rsp_asm.py")),
        Stage("CPU asm templates", (PYTHON, "tests/n64_asm/test_n64_asm.py"), environment=environment),
        Stage("generic asm-template checker", (PYTHON, "tests/asm_check/test_asm_check.py"), environment=environment),
        Stage("RSP asm templates", (PYTHON, "tests/rsp_templates/test_rsp_templates.py"), environment=environment),
        Stage("asm template ROM probe", ("./odin", "check", "tests/n64_asm/rom", "-target:n64", "-vet", "-warnings-as-errors")),
        Stage("bit_field ROM probe", ("./odin", "check", "tests/n64_bit_field/rom", "-target:n64", "-vet", "-warnings-as-errors")),
        Stage("core:math acos/asin ROM probe", ("./odin", "check", "tests/n64_math_acos/rom", "-target:n64", "-vet", "-warnings-as-errors")),
        Stage("by-value parameter ROM probe", ("./odin", "check", "tests/n64_by_value_params/rom", "-target:n64", "-vet", "-warnings-as-errors")),
        Stage("standalone runtime probe", ("./odin", "check", "tests/n64_runtime", "-target:n64", "-vet", "-warnings-as-errors")),
        Stage("runtime probe code generation", ("./odin", "build", "tests/n64_runtime", "-target:n64", "-build-mode:obj", f"-out:{runtime_objects}")),
        Stage("core:mem target check", ("./odin", "check", "tests/n64_core_mem", "-target:n64", "-no-entry-point", "-vet", "-warnings-as-errors")),
        Stage("crt-less probe code generation", ("./odin", "build", "tests/n64_build/crtless/app", "-target:n64", "-no-crt",
            "-build-mode:obj", "-vet", "-warnings-as-errors", f"-out:{crtless_objects}")),
        Stage("crt-less probe code generation with the embedder's mem procs", ("./odin", "build", "tests/n64_build/crtless/app",
            "-target:n64", "-no-crt", "-define:ODIN_N64_EMBEDDER_MEM=true", "-build-mode:obj", "-vet", "-warnings-as-errors",
            f"-out:{crtless_mem_objects}")),
    ]

def full_stages(sdk: Path, runner: str, artifacts: Path) -> list[Stage]:
    environment = {
        "N64_INST": str(sdk), "ARES_TEST": runner, "ODIN": str(ODIN_ROOT / "odin"),
        "N64_VALIDATION_MODE": "full",
    }
    rom = str(artifacts / "runtime.z64")
    asm_rom = str(artifacts / "asm.z64")
    bit_field_rom = str(artifacts / "bit_field.z64")
    math_acos_rom = str(artifacts / "math_acos.z64")
    by_value_rom = str(artifacts / "by_value_params.z64")
    by_value_speed_rom = str(artifacts / "by_value_params-speed.z64")
    crtless_rom = str(artifacts / "crtless.z64")
    crtless_mem_rom = str(artifacts / "crtless-mem.z64")
    overlay_rom = str(artifacts / "overlay.z64")
    overlay_assets = str(artifacts / "overlay-assets")
    return [
        Stage("check SDK files and tools", (PYTHON, "tests/o64_abi/validate_sdk.py", str(sdk)), environment=environment),
        Stage("N64 public build suite", (PYTHON, "tests/n64_build/test_n64_build.py"), environment=environment),
        Stage("ROM link fills a marked gap", (PYTHON, "tests/n64_text_gap_fill/test_text_gap_fill.py"), environment=environment),
        Stage("Odin O64 ABI differential", (PYTHON, "tests/o64_abi/differential.py"), environment=environment),
        Stage("linked O64 ABI ROM", ("make", "-C", "tests/o64_abi/interop", "clean", "all", "check"), environment=environment),
        Stage("build standalone runtime ROM", ("./odin", "build", "tests/n64_runtime", "-target:n64", *EMBEDDER_FLAGS, f"-out:{rom}"), environment=environment),
        Stage("standalone runtime lifecycle", (runner, "tests/n64_runtime/runtime.test.js", rom, "--timeout", "30"), environment=environment),
        Stage("build asm template ROM", ("./odin", "build", "tests/n64_asm/rom", "-target:n64", *EMBEDDER_FLAGS, f"-out:{asm_rom}"), environment=environment),
        Stage("asm template ROM run", (runner, "tests/n64_asm/rom.test.js", asm_rom, "--timeout", "30"), environment=environment),
        Stage("build bit_field ROM", ("./odin", "build", "tests/n64_bit_field/rom", "-target:n64", *EMBEDDER_FLAGS, f"-out:{bit_field_rom}"), environment=environment),
        Stage("bit_field ROM run", (runner, "tests/n64_bit_field/rom.test.js", bit_field_rom, "--timeout", "30"), environment=environment),
        Stage("build core:math acos/asin ROM", ("./odin", "build", "tests/n64_math_acos/rom", "-target:n64", *EMBEDDER_FLAGS, f"-out:{math_acos_rom}"), environment=environment),
        Stage("core:math acos/asin ROM run", (runner, "tests/n64_math_acos/rom.test.js", math_acos_rom, "--timeout", "30"), environment=environment),
        Stage("build by-value parameter ROM", ("./odin", "build", "tests/n64_by_value_params/rom", "-target:n64", *EMBEDDER_FLAGS, f"-out:{by_value_rom}"), environment=environment),
        Stage("by-value parameter ROM run", (runner, "tests/n64_by_value_params/rom.test.js", by_value_rom, "--timeout", "30"), environment=environment),
        Stage("build by-value parameter ROM at -o:speed", ("./odin", "build", "tests/n64_by_value_params/rom", "-target:n64", *EMBEDDER_FLAGS, "-o:speed",
            f"-out:{by_value_speed_rom}"), environment=environment),
        Stage("by-value parameter ROM run at -o:speed", (runner, "tests/n64_by_value_params/rom.test.js", by_value_speed_rom, "--timeout", "30"),
            environment=environment),
        Stage("build crt-less ROM", ("./odin", "build", "tests/n64_build/crtless/app", "-target:n64", "-no-crt",
            "-n64-sdk:tests/n64_build/crtless/crtless.sdk", f"-out:{crtless_rom}"), environment=environment),
        Stage("crt-less ROM run", (runner, "tests/n64_build/crtless/crtless.test.js", crtless_rom, "--timeout", "30"), environment=environment),
        Stage("build crt-less ROM with the embedder's mem procs", ("./odin", "build", "tests/n64_build/crtless/app", "-target:n64", "-no-crt",
            "-define:ODIN_N64_EMBEDDER_MEM=true", "-n64-sdk:tests/n64_build/crtless/crtless.sdk", f"-out:{crtless_mem_rom}"),
            environment=environment),
        Stage("crt-less ROM run with the embedder's mem procs", (runner, "tests/n64_build/crtless/crtless.test.js", crtless_mem_rom,
            "--timeout", "30"), environment=environment),
        Stage("empty Odin overlay assets", (PYTHON, "-c", "import pathlib, shutil, sys; path = pathlib.Path(sys.argv[1]); "
            "shutil.rmtree(path, ignore_errors=True); path.mkdir()", overlay_assets)),
        Stage("build Odin overlay ROM", ("./odin", "build", "tests/n64_build/overlay/app", "-target:n64", "-no-crt",
            "-n64-sdk:tests/n64_build/overlay/overlay.sdk", f"-n64-assets:{overlay_assets}",
            "-n64-dso:overlay.dso=tests/n64_build/overlay/overlay", f"-out:{overlay_rom}"), environment=environment),
        Stage("Odin overlay ROM run", (runner, "tests/n64_build/overlay/overlay.test.js", overlay_rom, "--timeout", "30"), environment=environment),
    ]

def run_stages(stages: list[Stage], artifacts: Path) -> int:
    artifacts.mkdir(parents=True, exist_ok=True)
    for index, stage in enumerate(stages, 1):
        print(f"\n==> [{index}/{len(stages)}] {stage.name}", flush=True)
        name = re.sub(r"[^a-z0-9]+", "-", stage.name.lower()).strip("-") + ".log"
        log_path = artifacts / name
        with log_path.open("w", encoding="utf-8") as log:
            try:
                process = subprocess.Popen(stage.command, cwd=stage.cwd,
                    env={**os.environ, **stage.environment}, text=True,
                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                assert process.stdout is not None
                for line in process.stdout:
                    print(line, end="", flush=True)
                    log.write(line)
                process.stdout.close()
                result = process.wait()
            except OSError as error:
                print(str(error), file=log)
                print(f"Cannot start {stage.name}: {error}", file=sys.stderr)
                result = 1
        if result:
            print(f"FAILED: {stage.name}; retained log: {log_path}", file=sys.stderr)
            return result
        print(f"PASS: {stage.name}", flush=True)
    return 0

def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("quick", "full"))
    parser.add_argument("--list", action="store_true", help="list stages without running checks")
    parser.add_argument("--artifacts", type=Path, help="parent directory for unique retained logs")
    args = parser.parse_args()
    sdk = Path(os.environ.get("N64_INST", "/missing-sdk")).expanduser().resolve()
    runner = os.environ.get("ARES_TEST", "ares-test")
    if args.list:
        stages = quick_stages()
        if args.mode == "full":
            stages += full_stages(sdk, runner, Path("/artifacts"))
        for stage in stages:
            print(stage.name)
        return 0
    if not (ODIN_ROOT / "odin").is_file():
        parser.error("build Odin first using an explicit compatible LLVM_CONFIG")
    if args.mode == "full":
        if not os.environ.get("N64_INST") or not sdk.is_dir():
            parser.error("full mode requires explicit N64_INST; see N64_BUILD.md")
        if not os.environ.get("ARES_TEST") or not shutil.which(runner):
            parser.error("full mode requires an executable ARES_TEST; use Odin64 for cross-repository qualification")
        if not os.environ.get("ODIN_N64_LLVM_BIN") and not os.environ.get("LLVM_CONFIG"):
            parser.error("full mode requires LLVM_CONFIG or ODIN_N64_LLVM_BIN for the fork's clang and llvm-nm")
    base = (args.artifacts or ODIN_ROOT / ".n64-validation-artifacts").expanduser().resolve()
    base.mkdir(parents=True, exist_ok=True)
    artifacts = Path(tempfile.mkdtemp(prefix=f"{args.mode}-", dir=base))
    stages = quick_stages(artifacts)
    if args.mode == "full":
        stages += full_stages(sdk, runner, artifacts)
    print(f"Compiler validation artifacts: {artifacts}")
    return run_stages(stages, artifacts)

if __name__ == "__main__":
    raise SystemExit(main())
