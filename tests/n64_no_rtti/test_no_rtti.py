#!/usr/bin/env python3
"""SDK-free check that -no-rtti builds N64 code that uses `any`, enum and bit_set ranges, typeids and #soa."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
ODIN = Path(os.environ.get("ODIN", ROOT / "odin")).resolve()
HERE = Path(__file__).parent
# LLVM's private-symbol prefix is `$` for MIPS in the fork and `.L` in stock LLVM.
ENUM_ARRAY_LABEL = r'^"?((?:\.L|\$)?\$enum_range_values-[^:"\n]*)"?:$'


def build(directory, fixture, target, *options, modules="-use-single-module"):
    out = Path(directory) / fixture / f"{fixture}.S"
    out.parent.mkdir(exist_ok=True)
    result = subprocess.run([str(ODIN), "build", str(HERE / fixture), f"-target:{target}", "-no-rtti", *options,
                             "-build-mode:asm", "-no-entry-point", modules, f"-out:{out}"],
                            capture_output=True, text=True)
    return result, "".join(path.read_text() for path in sorted(out.parent.glob("*.S"))) if result.returncode == 0 else ""


def data_block(assembly, label_prefix):
    block = re.search(rf'^"?{re.escape(label_prefix)}"?:\n((?:\s+\.(?:8byte|dword|quad)\s+-?\w+\n)+)', assembly, re.M)
    if block is None:
        raise AssertionError(f"{label_prefix} not found in the assembly")
    return [int(value, 0) for value in re.findall(r"\.(?:8byte|dword|quad)\s+(-?\w+)", block[1])]


class NoRttiOnN64(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with tempfile.TemporaryDirectory(prefix="odin-n64-no-rtti-") as directory:
            cls.result, cls.assembly = build(directory, "fixture", "n64", "-o:none")
            cls.refused, _ = build(directory, "type_info_of", "n64", "-o:none")
            cls.other_target, _ = build(directory, "fixture", "freestanding_amd64_sysv", "-o:none")
            (Path(directory) / "release").mkdir()
            cls.release, cls.release_assembly = build(Path(directory) / "release", "fixture", "n64", "-o:speed",
                                                      "-no-type-assert", "-no-bounds-check",
                                                      modules="-use-separate-modules")

    def test_the_fixture_builds(self):
        self.assertEqual(self.result.returncode, 0, self.result.stderr)

    def test_no_type_info_table_is_emitted(self):
        self.assertNotIn(".odinti", self.assembly)
        self.assertNotIn("__$type_info_data", self.assembly)

    def test_enum_range_reads_a_constant_array_of_the_enum_values(self):
        arrays = sorted(data_block(self.assembly, label) for label in
                        re.findall(ENUM_ARRAY_LABEL, self.assembly, re.M))
        self.assertEqual(arrays, sorted([[-5, 20], [3, 7, 11]] + [[i, i + 10] for i in range(8)]))

    def test_ranges_over_an_enum_share_one_array_and_an_empty_enum_has_none(self):
        self.assertEqual(len(re.findall(ENUM_ARRAY_LABEL, self.assembly, re.M)), 10)

    def test_a_release_build_in_separate_modules_emits_no_type_info_table(self):
        self.assertEqual(self.release.returncode, 0, self.release.stderr)
        self.assertNotIn(".odinti", self.release_assembly)
        self.assertNotIn("__$type_info_data", self.release_assembly)

    def test_type_info_of_stays_refused(self):
        self.assertNotEqual(self.refused.returncode, 0)
        self.assertIn("'type_info_of' has been disallowed", self.refused.stderr)

    def test_any_stays_refused_on_other_targets(self):
        self.assertNotEqual(self.other_target.returncode, 0)
        self.assertIn("type, any, which has been disallowed", self.other_target.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
