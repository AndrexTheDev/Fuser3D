#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the runner: the part that turns a subprocess into a verdict.

The interesting cases are the ones that are *not* an add-on failing: a harness that dies,
a run that hangs, a result line that never appears. Each of those has to become a visible
classification, because "no output" read as "fine" is how a gate quietly stops working.
"""

from __future__ import annotations

import json
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import corpus as corpus_mod  # noqa: E402
import run as run_mod  # noqa: E402
from harness import MARKER  # noqa: E402


class PrintEnvTest(unittest.TestCase):
    def test_export_lines_become_a_dict(self):
        parsed = run_mod.parse_print_env(
            "export LD_LIBRARY_PATH=/a:/b\nexport PYTHONPATH=/c\n# comment\n")
        self.assertEqual(parsed, {"LD_LIBRARY_PATH": "/a:/b", "PYTHONPATH": "/c"})

    def test_something_that_is_not_a_script_yields_nothing(self):
        self.assertEqual(run_mod.parse_print_env("not an export line\n"), {})

    def test_values_may_contain_equals_signs(self):
        self.assertEqual(run_mod.parse_print_env("export K=a=b\n"), {"K": "a=b"})


class PythonChoiceTest(unittest.TestCase):
    def test_an_explicit_interpreter_wins(self):
        self.assertEqual(run_mod.choose_python("/custom/python", Path("/nope"), "/fallback"),
                         "/custom/python")

    def test_the_toolchain_is_preferred_when_it_exists(self):
        with tempfile.TemporaryDirectory() as work:
            toolchain = Path(work) / "python3.13"
            toolchain.write_text("")
            self.assertEqual(run_mod.choose_python(None, toolchain, "/fallback"), str(toolchain))

    def test_without_a_toolchain_the_running_interpreter_is_used(self):
        # This is the CI case: bpy comes from PyPI, there is no .toolchain, and a hard-coded
        # path turned the gate into a stack trace inside subprocess.Popen.
        self.assertEqual(run_mod.choose_python(None, Path("/nope"), "/fallback"), "/fallback")


class RunOneTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.root = Path(self.directory.name)

    def tearDown(self):
        self.directory.cleanup()

    def harness(self, body: str) -> Path:
        path = self.root / "fake_harness.py"
        path.write_text(textwrap.dedent(body), encoding="utf-8")
        return path

    def test_a_marked_line_becomes_the_result(self):
        harness = self.harness(f"""
            import json
            print("noise before")
            print("{MARKER}" + json.dumps({{"slug": "x", "class": "registers"}}))
        """)
        result = run_mod.run_one(sys.executable, harness, {"slug": "x"},
                                 dict(**__import__("os").environ), 60)
        self.assertEqual(result["class"], "registers")

    def test_a_harness_that_crashes_is_a_crash_not_a_pass(self):
        harness = self.harness("raise SystemExit('boom')")
        result = run_mod.run_one(sys.executable, harness, {"slug": "x"}, {}, 60)
        self.assertEqual(result["class"], "crash")
        self.assertEqual(result["error"]["type"], "NoResult")

    def test_a_harness_that_hangs_is_a_timeout(self):
        harness = self.harness("import time\ntime.sleep(30)")
        result = run_mod.run_one(sys.executable, harness, {"slug": "x"}, {}, 0.5)
        self.assertEqual(result["class"], "timeout")

    def test_the_reason_survives_the_subprocess(self):
        harness = self.harness(f"""
            import json
            print("{MARKER}" + json.dumps({{"slug": "x", "class": "known-failure",
                                           "error": {{"stage": "enable", "type": "ModuleNotFoundError",
                                                      "message": "No module named 'bgl'"}}}}))
        """)
        result = run_mod.run_one(sys.executable, harness, {"slug": "x"}, {}, 60)
        self.assertIn("bgl", result["error"]["message"])


class ReportTest(unittest.TestCase):
    def test_the_report_names_the_differences_by_slug(self):
        # The runner's contract: a report that names the add-on, not "one or more add-ons
        # behaved unexpectedly" - which is a sentence that costs an hour to investigate.
        measurements = [
            {"slug": "good", "class": "registers", "ok": True, "error": None, "seconds": 0.1},
            {"slug": "broken", "class": "known-failure", "ok": False, "seconds": 0.2,
             "error": {"stage": "enable", "type": "ModuleNotFoundError",
                       "message": "No module named 'bgl'"}},
        ]
        skipped = [{"slug": "gap", "reason": "toolchain lacks _ctypes"}]
        report = run_mod.build_report("5.2.5", measurements, skipped)
        self.assertEqual(report["failed"], ["broken"])
        self.assertEqual(report["classes"], {"registers": 1, "known-failure": 1})
        self.assertEqual(report["skipped"][0]["slug"], "gap")
        self.assertEqual(report["measured"], 2)

    def test_main_refuses_a_corpus_it_cannot_validate(self):
        with tempfile.TemporaryDirectory() as work:
            corpus_path = Path(work) / "corpus.json"
            corpus_path.write_text(json.dumps({"schema": corpus_mod.SCHEMA, "blender": "5.2.5",
                                               "addons": []}))
            self.assertEqual(run_mod.main(["--corpus", str(corpus_path), "--bundled-only",
                                           "--quiet"]), 1)

    def test_main_reports_an_unreadable_file_as_exit_two(self):
        with tempfile.TemporaryDirectory() as work:
            broken = Path(work) / "broken.json"
            broken.write_text("{not json")
            self.assertEqual(run_mod.main(["--corpus", str(broken), "--quiet"]), 2)


class SummaryTest(unittest.TestCase):
    def test_counts_split_by_kind_and_expectation(self):
        bundle = corpus_mod.Addon(slug="a", name="A", kind="bundled", package="a",
                                  license="GPL-3.0-or-later", exercises=["operators"],
                                  expect="registers", path="addons_core/a")
        third = corpus_mod.Addon(slug="b", name="B", kind="third-party", package="b",
                                 license="MIT", exercises=["import"], expect="known-failure",
                                 reason="removed API", repo="o/r", commit="a" * 40,
                                 sha256="b" * 64, package_path="b")
        counts = corpus_mod.summary(corpus_mod.Corpus("5.2.5", [bundle, third]))
        self.assertEqual(counts, {"registers": 1, "known-failure": 1,
                                  "bundled": 1, "third-party": 1})


if __name__ == "__main__":
    unittest.main()
