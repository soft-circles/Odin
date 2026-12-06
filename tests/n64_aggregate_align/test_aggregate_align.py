#!/usr/bin/env python3
"""SDK-free check that the N64 (MIPS O64) backend keeps an aggregate's alignment on its indirect parameters, its sret pointer and its copies."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
ODIN = Path(os.environ.get("ODIN", ROOT / "odin")).resolve()
FIXTURE = Path(__file__).parent / "fixture"


def build_ir():
    with tempfile.TemporaryDirectory(prefix="odin-n64-aggregate-align-") as out:
        subprocess.run([str(ODIN), "build", str(FIXTURE), "-target:n64", "-o:speed", "-build-mode:llvm-ir",
                        "-no-entry-point", "-use-single-module", f"-out:{out}"],
                       check=True, capture_output=True, text=True, timeout=120)
        return "\n".join(path.read_text() for path in Path(out).glob("*.ll"))


def function(ir, name):
    body = re.search(rf"^define [^\n]*@{re.escape(name)}\(.*?^}}$", ir, re.M | re.S)
    if body is None:
        raise AssertionError(f"@{name} not found in the IR")
    return body[0]


class AggregateAlignment(unittest.TestCase):
    def setUp(self):
        self.ir = build_ir()

    def test_sret_and_indirect_parameters_carry_the_type_alignment(self):
        self.assertRegex(function(self.ir, "mat4_to_fixed").splitlines()[0], r"sret\(%\"[^\"]*Mat4_FP\"\) align 16 ",
                         "the 16-aligned result is not an align 16 sret pointer")
        self.assertRegex(function(self.ir, "mat4_mul").splitlines()[0], r"sret\(\[16 x float\]\) align 8 ")
        self.assertRegex(function(self.ir, "mat4_mul").splitlines()[0], r"ptr noalias readonly align 8 [^,]*%0,",
                         "the matrix parameter is not an align 8 pointer")

    def test_a_copy_of_a_just_written_aggregate_keeps_the_alignment(self):
        copy = re.search(r"call void @llvm\.memcpy[^\n]*align (\d+)[^\n]*align (\d+)[^\n]*i64 64,", function(self.ir, "mul_into"))
        self.assertIsNotNone(copy, "mul_into does not copy the product with one memcpy")
        self.assertEqual(copy.group(1), "8", "the copy's destination lost its alignment")

    def test_a_whole_written_aggregate_of_narrow_fields_is_stored_in_wide_words(self):
        stores = re.findall(r"^\s*store (\S+) ", function(self.ir, "write_particles"), re.M)
        self.assertEqual(stores, ["i64"] * 3, "the 24-byte element is not stored as three 64-bit words")


if __name__ == "__main__":
    unittest.main(verbosity=2)
