#!/usr/bin/env python3
"""End-to-end check that the ROM link fills the gap a linker script marks with __odin_n64_fill."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
ODIN = Path(os.environ.get("ODIN", ROOT / "odin")).resolve()
HERE = Path(__file__).resolve().parent
FIXTURE = HERE / "fixture"
GAP_END = 0x80001000
ENTRY = re.compile(r"^([0-9a-f]{8}) [0-9a-f]{8} +([0-9a-f]+) +(\d+) (\s*)(.*)$")


def configured_sdk():
	configured = os.environ.get("N64_INST")
	if configured:
		return Path(configured).expanduser().resolve()
	default = Path.home() / "n64_toolchain"
	return default.resolve() if default.is_dir() else None


def map_entries(text):
	entries = []
	for line in text.splitlines():
		match = ENTRY.match(line)
		if match:
			entries.append((int(match[1], 16), int(match[2], 16), int(match[3]), len(match[4]), match[5]))
	return entries


def symbol(entries, name):
	return next(address for address, _, _, indent, text in entries if indent == 8 and text == f"{name} = .")


def sections_between(entries, start, end):
	return [(address, size, align) for address, size, align, indent, text in entries
	        if indent == 8 and ":(" in text and size > 0 and start <= address < end]


def names_between(entries, start, end):
	return {text for address, size, _, indent, text in entries if indent == 8 and ":(" in text and size > 0 and start <= address < end}


class TextGapFill(unittest.TestCase):
	@classmethod
	def setUpClass(cls):
		if not ODIN.is_file():
			raise unittest.SkipTest(f"Odin compiler not found: {ODIN}")
		if os.environ.get("N64_VALIDATION_MODE") == "quick":
			raise unittest.SkipTest("end-to-end SDK builds are disabled in quick validation")
		sdk = configured_sdk()
		if sdk is None or not (sdk / "bin/n64tool").is_file():
			raise unittest.SkipTest("set N64_INST to run the N64 gap fill test")
		cls.environment = {**os.environ, "N64_INST": str(sdk)}

	def setUp(self):
		temporary = tempfile.TemporaryDirectory(prefix="odin-n64-gap-")
		self.addCleanup(temporary.cleanup)
		self.root = Path(temporary.name)

	def build(self, description):
		out = self.root / "gap.z64"
		result = subprocess.run([str(ODIN), "build", str(FIXTURE), "-target:n64", "-no-crt", f"-n64-sdk:{description}",
		                         "-keep-temp-files", f"-out:{out}"], env=self.environment, text=True,
		                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
		return result, self.root / "gap.n64-build"

	def test_the_link_fills_the_gap_with_the_sections_after_it_until_none_still_fits(self):
		result, build = self.build(HERE / "gap.sdk")
		self.assertEqual(result.returncode, 0, result.stdout)
		entries = map_entries((build / "odin-n64.map").read_text())
		start, end = symbol(entries, "__odin_n64_fill"), symbol(entries, "__odin_n64_fill_end")
		self.assertEqual(end, GAP_END)
		placed = sections_between(entries, start, end)
		self.assertTrue(placed, "nothing was placed in the gap")
		filled = max(address + size for address, size, _ in placed)
		for address, size, align in sections_between(entries, symbol(entries, "__odin_n64_fill_from"), symbol(entries, "__odin_n64_fill_to")):
			self.assertGreater(-(-filled // align) * align + size, end, f"the section at {address:#x} of {size} bytes still fits the gap")
		first = map_entries((build / "odin-n64.first.map").read_text())
		region = names_between(first, symbol(first, "__odin_n64_fill_from"), symbol(first, "__odin_n64_fill_to"))
		self.assertLessEqual(names_between(entries, start, end), region)

	def test_a_script_without_a_gap_links_once(self):
		result, build = self.build(ROOT / "tests/n64_embedder/n64_embedder.sdk")
		self.assertEqual(result.returncode, 0, result.stdout)
		self.assertFalse((build / "odin-n64.ld").exists())
		self.assertFalse((build / "odin-n64.first.map").exists())

	def test_a_script_that_marks_two_gaps_fails_the_build(self):
		script = (HERE / "gap.ld").read_text().replace("__odin_n64_fill_end = .;", "__odin_n64_fill_end = .;\n\t\t__odin_n64_fill = .;")
		(self.root / "twice.ld").write_text(script)
		(self.root / "twice.sdk").write_text((HERE / "gap.sdk").read_text().replace("{dir}/gap.ld", "{dir}/twice.ld"))
		result, _ = self.build(self.root / "twice.sdk")
		self.assertNotEqual(result.returncode, 0, result.stdout)
		self.assertIn("marks more than one gap", result.stdout)

	def test_a_gap_whose_end_moves_with_what_fills_it_fails_the_build(self):
		script = (HERE / "gap.ld").read_text().replace(f". = {GAP_END:#x};", ". = . + 0x200;")
		(self.root / "moving.ld").write_text(script)
		(self.root / "moving.sdk").write_text((HERE / "gap.sdk").read_text().replace("{dir}/gap.ld", "{dir}/moving.ld"))
		result, _ = self.build(self.root / "moving.sdk")
		self.assertNotEqual(result.returncode, 0, result.stdout)
		self.assertIn("the end must not depend on what precedes it", result.stdout)


if __name__ == "__main__":
	unittest.main(verbosity=2)
