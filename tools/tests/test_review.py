#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.11"
# dependencies = ["libclang==18.1.1", "pillow==12.0.0"]
# ///
"""Tries to get past tools/store_review.py. Every file in tools/tests/hostile is
an attack or an honest mistake; its second line says what the check must answer.

  uv run tools/tests/test_review.py            # the text and the tree: a minute
  uv run tools/tests/test_review.py --full     # also builds modules and runs effects

A new trick comes here first, as a file that the check lets through.
"""
import re
import shutil
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import module  # noqa: E402
import store  # noqa: E402
import store_review as review  # noqa: E402

HOSTILE = sorted((ROOT / "tools/tests/hostile").glob("*.cpp"))
FULL = "--full" in sys.argv
# Caught by the lamp's build or by running, not by reading.
LATE = {"RegisterMacro", "BigStack", "Globals", "BigArena", "NotExported",
        "OutOfBounds", "PixelIndex", "DivideByParam", "Hang", "Strobe", "Seam", "Dark"}
# Built-in effects written before the rules for strangers, with writable pointers
# or macros of their own. Not a list to grow: a new effect should fit the rules.
OLDER = {"Aquarium", "Clock", "Fireworks", "Life", "NeonSign", "NixieClock", "RunningText", "SandDigits", "Seasons",
         "TetrisClock", "WinterVillage"}


def expected(path):
    return re.match(r"// expect: (.+)", path.read_text(encoding="utf-8").splitlines()[1])[1]


class Hostile(unittest.TestCase):
    def test_every_sample_is_refused_for_its_own_reason(self):
        for path in HOSTILE:
            late = path.stem in LATE
            if late and not FULL:
                continue
            with self.subTest(path.stem):
                f, out = review.review(path, run=late)
                shutil.rmtree(out, ignore_errors=True)
                self.assertTrue(any(expected(path) in e for e in f.errors), f"answered: {f.errors}")

    def test_late_samples_do_pass_the_reading(self):
        """Otherwise the later checks would be tested by nothing."""
        for path in (p for p in HOSTILE if p.stem in LATE):
            with self.subTest(path.stem):
                f = review.Findings()
                review.check_text(path, f)
                review.check_tree(path, f)
                self.assertEqual(f.errors, [])

    def test_nothing_of_a_refused_text_reaches_the_compiler(self):
        called = []
        original, review.check_tree = review.check_tree, lambda *a: called.append(a)
        try:
            review.review(ROOT / "tools/tests/hostile/IncludeSecret.cpp", run=False)
        finally:
            review.check_tree = original
        self.assertEqual(called, [])


class Honest(unittest.TestCase):
    def test_built_in_effects_fit_the_rules(self):
        tc = module.Toolchain()
        for path in sorted(store.EFFECTS.glob("*.cpp")):
            with self.subTest(path.stem):
                f = review.Findings()
                code = review.check_text(path, f)
                review.check_tree(path, f)
                review.check_macros(tc, path, code, f)
                if path.stem in OLDER:
                    self.assertNotEqual(f.errors, [], "fits now: take it off the OLDER list")
                else:
                    self.assertEqual(f.errors, [])

    def test_template_passes(self):
        path = ROOT / "store/template/MyEffect.cpp"
        f, out = review.review(path, run=FULL)
        self.assertEqual(f.errors, [])
        if FULL:
            for name in ("sheet.png", "sheet-back.png", "sheet.webp"):
                self.assertTrue((out / name).stat().st_size > 1000, name)

    def test_the_list_names_real_things(self):
        for name in review.allowed_names():
            self.assertRegex(name, r"^[A-Za-z_]\w*(::[A-Za-z_]\w*)*\+?$")

    def test_report_carries_no_markup_of_the_author(self):
        f = review.Findings()
        f.error("`x` <img src=y> @somebody [a](http://b)")
        text = review.text_report("A.cpp", f)
        self.assertNotIn("<img", text.replace("\\<", ""))
        self.assertNotIn(" @somebody", text)


if __name__ == "__main__":
    unittest.main(argv=[a for a in sys.argv if a != "--full"], verbosity=2)
