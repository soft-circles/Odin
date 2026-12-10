#!/usr/bin/env python3
"""SDK-free check that -target:n64 gives each procedure its own section, so the ROM link's --gc-sections can drop it."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
ODIN = Path(os.environ.get("ODIN", ROOT / "odin")).resolve()
FIXTURE = Path(__file__).parent / "fixture"


def build_asm(target):
    with tempfile.TemporaryDirectory(prefix="odin-n64-sections-") as directory:
        out = Path(directory) / "fixture.S"
        subprocess.run([str(ODIN), "build", str(FIXTURE), f"-target:{target}", "-o:speed",
                        "-build-mode:asm", "-no-entry-point", "-use-single-module", f"-out:{out}"], check=True)
        return out.read_text()


def section_of(asm, symbol):
    section = None
    for line in asm.splitlines():
        directive = re.match(r"\s*\.(section\s+\"?([^,\"\s]+)\"?|text|data|bss)\b", line)
        if directive:
            section = directive[2] or "." + directive[1]
        if re.match(rf'^"?{re.escape(symbol)}"?:', line):
            return section
    raise AssertionError(f"{symbol} is not defined in the assembly")


class FunctionSections(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.asm = build_asm("n64")

    def test_each_procedure_has_its_own_section(self):
        self.assertEqual(section_of(self.asm, "called"), ".text.called")
        self.assertEqual(section_of(self.asm, "unused"), ".text.unused")

    def test_jump_table_goes_with_its_procedure(self):
        table = re.search(r"^((?:\$|\.L)JTI\d+_\d+):", self.asm, re.M)
        self.assertIsNotNone(table, "dispatch's switch built no jump table")
        self.assertEqual(section_of(self.asm, table[1]), ".rodata.dispatch")

    def test_link_section_is_kept(self):
        self.assertEqual(section_of(self.asm, "placed"), ".text.hot")


class FreestandingKeepsText(unittest.TestCase):
    def test_freestanding_mips32be_keeps_one_text_section(self):
        self.assertEqual(section_of(build_asm("freestanding_mips32be"), "unused"), ".text")


if __name__ == "__main__":
    unittest.main(verbosity=2)
