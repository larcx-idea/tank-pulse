"""Regression tests for tools/check_docs.py (review of 2026-11-28).

The review found the install guide asked for a Metri-Pack crimp tool with no price and for a cable
nobody could find. These tests put the old wording back into a temporary copy of the docs and check
that tools/check_docs.py rejects it, and that the docs as shipped pass.

Run from the repo root: python3 -m unittest discover -s tools
"""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SCRIPT = os.path.join(HERE, "check_docs.py")

OLD_TOOL_LINE = ("- A crimp tool for Metri-Pack 150 sealed terminals (Mouser lists Aptiv 13782722 for the BOM "
                 "terminals; not checked by us).\n")
OLD_DRY_FIT = ("   - **Dry-fit first.** Push the empty Aptiv 12110293 housing onto the sensor's connector until it "
               "latches.\n")


class DocsCheck(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        for rel in ("README.md", "docs/install.md", "hardware/bom.csv"):
            os.makedirs(os.path.join(self.tmp, os.path.dirname(rel)), exist_ok=True)
            shutil.copy(os.path.join(ROOT, rel), os.path.join(self.tmp, rel))
        with open(os.path.join(self.tmp, "docs/install.md"), encoding="utf-8") as f:
            self.install = f.read()

    def tearDown(self):
        shutil.rmtree(self.tmp)

    def run_check(self, install=None):
        if install is not None:
            with open(os.path.join(self.tmp, "docs/install.md"), "w", encoding="utf-8") as f:
                f.write(install)
        return subprocess.run([sys.executable, SCRIPT, "--root", self.tmp], capture_output=True, text=True)

    def test_docs_as_shipped_pass(self):
        r = self.run_check()
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_unpriced_crimp_tool_in_tools_list_is_rejected(self):
        bad = self.install.replace("## Tools\n\n", "## Tools\n\n" + OLD_TOOL_LINE, 1)
        r = self.run_check(bad)
        self.assertEqual(r.returncode, 1)
        self.assertIn("asks for a crimp tool", r.stdout)

    def test_inline_housing_in_dry_fit_step_is_rejected(self):
        bad = self.install.replace("   - **Dry-fit first.**", OLD_DRY_FIT + "   - **Dry-fit first.**", 1)
        r = self.run_check(bad)
        self.assertEqual(r.returncode, 1)
        self.assertIn("12110293", r.stdout)

    def test_missing_lead_tagging_is_rejected(self):
        bad = self.install.replace("All three pigtail leads are black", "The pigtail leads are coloured", 1)
        r = self.run_check(bad)
        self.assertEqual(r.returncode, 1)
        self.assertIn("tag them", r.stdout)

    def test_heat_shrink_after_soldering_is_rejected(self):
        bad = self.install.replace("cannot fit them after soldering", "can add them later", 1)
        r = self.run_check(bad)
        self.assertEqual(r.returncode, 1)
        self.assertIn("before soldering", r.stdout)


if __name__ == "__main__":
    unittest.main()
