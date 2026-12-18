#!/usr/bin/env python3
"""SDK-free check that an edit to one file does not move its procedures among another file's in the emitted code."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
ODIN = Path(os.environ.get("ODIN", ROOT / "odin")).resolve()
FIXTURE = Path(__file__).parent / "fixture"
PROCEDURES = ["a_first", "a_second", "b_first", "b_second"]


def emitted_order(edit=None):
    with tempfile.TemporaryDirectory(prefix="odin-n64-proc-order-") as directory:
        package = Path(directory) / "fixture"
        shutil.copytree(FIXTURE, package)
        if edit:
            edit(package)
        out = Path(directory) / "fixture.S"
        subprocess.run([str(ODIN), "build", str(package), "-target:n64", "-o:speed", "-build-mode:asm",
                        "-no-entry-point", "-use-single-module", f"-out:{out}"], check=True)
        labels = re.findall(r'^"?(\w+)"?:', out.read_text(), re.M)
        return [label for label in labels if label in PROCEDURES]


def lengthen_attributes(package):
    path = package / "a.odin"
    path.write_text(path.read_text().replace("@(export)", "@(export=true)"))


def wrap_in_when(package):
    path = package / "a.odin"
    header, body = path.read_text().split("\n\n", 1)
    indented = "\n".join("\t" + line if line else line for line in body.rstrip("\n").split("\n"))
    path.write_text(f"{header}\n\nwhen true {{\n{indented}\n}}\n")


class ProcedureOrder(unittest.TestCase):
    def test_procedures_are_grouped_by_file_in_source_order(self):
        self.assertEqual(emitted_order(), PROCEDURES)

    def test_a_longer_export_attribute_keeps_the_order(self):
        self.assertEqual(emitted_order(lengthen_attributes), PROCEDURES)

    def test_a_when_block_keeps_the_order(self):
        self.assertEqual(emitted_order(wrap_in_when), PROCEDURES)


if __name__ == "__main__":
    unittest.main(verbosity=2)
