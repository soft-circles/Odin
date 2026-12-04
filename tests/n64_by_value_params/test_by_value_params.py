#!/usr/bin/env python3
"""SDK-free check that the N64 (MIPS O64) ABI gives parameters over 16 bytes the by-value rules of the Odin convention."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
ODIN = Path(os.environ.get("ODIN", ROOT / "odin")).resolve()
FIXTURE = Path(__file__).parent / "fixture"
BIG = '%"n64_by_value_params::Big"'
G_BIG = '@"n64_by_value_params::g_big"'
G_MID = '@"n64_by_value_params::g_mid'  # optimized builds may split it into g_mid.0, g_mid.1 and g_mid.2


def build_ir(optimization):
    with tempfile.TemporaryDirectory(prefix="odin-n64-by-value-") as out:
        subprocess.run([str(ODIN), "build", str(FIXTURE), "-target:n64", f"-o:{optimization}", "-build-mode:llvm-ir",
                        "-no-entry-point", "-use-single-module", f"-out:{out}"],
                       check=True, capture_output=True, text=True, timeout=120)
        return "\n".join(path.read_text() for path in Path(out).glob("*.ll"))


def function(ir, name):
    body = re.search(rf"^define [^\n]*@{re.escape(name)}\(.*?^}}$", ir, re.M | re.S)
    if body is None:
        raise AssertionError(f"@{name} not found in the IR")
    return body[0]


def call(body, callee):
    calls = re.findall(rf"call [^\n]*@{re.escape(callee)}\(([^\n]*)\)", body)
    if len(calls) != 1:
        raise AssertionError(f"expected one call to @{callee}, found {len(calls)}:\n{body}")
    return calls[0]


class ByValueParameters(unittest.TestCase):
    def check(self, optimization):
        ir = build_ir(optimization)

        # O64 passes a struct wider than its four argument registers through a pointer, which nothing else writes.
        for callee in ("writes_global", "reads_only", "take_two"):
            self.assertRegex(function(ir, callee).splitlines()[0], rf"@{callee}\(ptr noalias ",
                             f"{callee}'s Big parameter is not a noalias pointer")

        # A struct that fits $4-$7 is still a value, and is not marked.
        self.assertRegex(function(ir, "writes_global_mid").splitlines()[0], r"@writes_global_mid\(\{ i64, i64, i64 \} inreg ")

        # The callee writes g_big, so the caller passes a copy of it.
        writes = function(ir, "call_writes_global")
        self.assertNotIn(G_BIG, call(writes, "writes_global"), "g_big is passed to a procedure that writes it")
        self.assertRegex(writes, rf"memcpy[^\n]*{re.escape(G_BIG)}, i32 64,", "g_big is not copied before the call")

        # The callee writes nothing outside its own frame, so the caller passes g_big itself.
        self.assertIn(G_BIG, call(function(ir, "call_reads_only"), "reads_only"))

        # Operands are read left to right: g_big is copied before mutate writes it.
        order = function(ir, "call_evaluation_order")
        self.assertNotIn(G_BIG, call(order, "take_two"), "take_two is given g_big after mutate wrote it")
        copy = re.search(rf"memcpy[^\n]*{re.escape(G_BIG)}, i32 64,", order)
        self.assertIsNotNone(copy, "g_big is not copied")
        self.assertLess(copy.start(), order.index("@mutate("), "g_big is copied after mutate runs")

        # A 24-byte struct is passed in registers, but is still read before a later operand writes it.
        order_mid = function(ir, "call_evaluation_order_mid")
        read = re.search(rf"load [^\n]*{re.escape(G_MID)}", order_mid)
        self.assertIsNotNone(read, "g_mid is not read")
        self.assertLess(read.start(), order_mid.index("@mutate_mid("), "g_mid is read after mutate_mid runs")

    def test_unoptimized(self):
        self.check("none")

    def test_optimized(self):
        self.check("speed")


if __name__ == "__main__":
    unittest.main(verbosity=2)
