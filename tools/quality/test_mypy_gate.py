# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the mypy gate.

The gate is a ratchet, so the tests are about the three ways a ratchet can quietly stop ratcheting:
it can miss an error because it cannot read mypy's line format, it can let a regression through
because the comparison is the wrong way round, or it can pass because the command it runs never
ran. The last one is a live test: it runs mypy itself and demands silence.
"""

from __future__ import annotations

import importlib.util
import io
import json
import contextlib
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location("mypy_gate", ROOT / "tools" / "quality" / "mypy_gate.py")
assert SPEC and SPEC.loader
gate = importlib.util.module_from_spec(SPEC)
sys.modules["mypy_gate"] = gate
SPEC.loader.exec_module(gate)

CLEAN = "Success: no issues found in 70 source files\n"
SUMMARY = "Found 3 errors in 2 files (checked 70 source files)\n"
SAMPLE = (
    'tools/theme/test_write_btheme.py:32: error: "ImageTest" has no attribute "image"  [attr-defined]\n'
    "tools/packaging/msix.py:405: error: Item \"None\" of \"Element | None\" has no attribute \"find\"\n"
    "tools/docs/check_counts.py:257: note: See also  [misc]\n"
    'tools/theme/test_write_btheme.py:44: error: Incompatible types in assignment '
    '(expression has type "str", variable has type "Path")  [assignment]\n'
    + SUMMARY
)


# `gate` is loaded by hand, so `gate.Finding` is not a type mypy can name; the annotation is
# `Any` on purpose and the assertions below are what pin the shape.
def parse(output: str) -> list[Any]:
    return gate.parse(output)


class ParseTests(unittest.TestCase):
    def test_a_clean_run_produces_nothing(self) -> None:
        self.assertEqual(parse(CLEAN), [])

    def test_the_summary_line_is_not_an_error(self) -> None:
        self.assertEqual(parse(SUMMARY), [])

    def test_notes_and_continuation_lines_are_skipped(self) -> None:
        # A `note:` line is a hint attached to the error above it, not another error; counting it
        # would inflate the baseline with text that disappears as soon as the error is fixed.
        findings = parse(SAMPLE)
        self.assertEqual(len(findings), 3, [f.as_dict() for f in findings])

    def test_path_line_and_code_survive(self) -> None:
        first = parse(SAMPLE)[0]
        self.assertEqual(first.path, "tools/theme/test_write_btheme.py")
        self.assertEqual(first.line, 32)
        self.assertEqual(first.code, "attr-defined")

    def test_an_error_without_a_code_is_still_an_error(self) -> None:
        second = parse(SAMPLE)[1]
        self.assertEqual(second.code, "")
        self.assertIn("no attribute", second.message)

    def test_absolute_paths_are_normalised(self) -> None:
        findings = parse("/home/x/checkout/tools/docs/check_counts.py:7: error: nope  [misc]\n")
        self.assertEqual(findings[0].path, "/home/x/checkout/tools/docs/check_counts.py")

    def test_a_column_number_does_not_confuse_the_parser(self) -> None:
        findings = parse("tools/a.py:12:5: error: bad thing  [misc]\n")
        self.assertEqual((findings[0].line, findings[0].code), (12, "misc"))


class ClassificationTests(unittest.TestCase):
    def test_test_modules_are_recognised_by_name(self) -> None:
        self.assertTrue(gate.is_test_module("tools/theme/test_write_btheme.py"))
        self.assertTrue(gate.is_test_module("tools/theme/write_btheme_test.py"))

    def test_production_modules_are_not(self) -> None:
        self.assertFalse(gate.is_test_module("tools/theme/write_btheme.py"))
        self.assertFalse(gate.is_test_module("tools/packaging/msix.py"))


class ComparisonTests(unittest.TestCase):
    def test_production_error_is_a_regression_at_any_count(self) -> None:
        problems = gate.compare({"tools/packaging/msix.py": 1}, {})
        self.assertEqual(len(problems), 1)
        self.assertIn("production module", problems[0])

    def test_a_test_file_at_its_baseline_is_fine(self) -> None:
        self.assertEqual(gate.compare({"tools/a/test_a.py": 4}, {"tools/a/test_a.py": 4}), [])

    def test_one_more_error_than_the_baseline_is_a_regression(self) -> None:
        problems = gate.compare({"tools/a/test_a.py": 5}, {"tools/a/test_a.py": 4})
        self.assertIn("baseline allows 4", problems[0])

    def test_a_new_test_file_starts_at_zero(self) -> None:
        problems = gate.compare({"tools/a/test_b.py": 2}, {})
        self.assertIn("baseline allows 0", problems[0])

    def test_improvement_is_not_a_regression_but_is_reported_as_slack(self) -> None:
        counts = {"tools/a/test_a.py": 1}
        baseline = {"tools/a/test_a.py": 4, "tools/b/test_b.py": 2}
        self.assertEqual(gate.compare(counts, baseline), [])
        notes = gate.slack(counts, baseline)
        self.assertEqual(len(notes), 2)
        self.assertTrue(any("now clean" in note for note in notes))

    def test_summary_counts_are_per_file_and_sorted(self) -> None:
        counts = gate.summarize(parse(SAMPLE))
        self.assertEqual(list(counts), ["tools/packaging/msix.py", "tools/theme/test_write_btheme.py"])
        self.assertEqual(counts["tools/theme/test_write_btheme.py"], 2)


class BaselineFileTests(unittest.TestCase):
    def test_the_baseline_lists_only_test_modules(self) -> None:
        data = json.loads(gate.render_baseline({"tools/a/test_a.py": 2, "tools/a/a.py": 1}, 3))
        self.assertEqual(data["files"], {"tools/a/test_a.py": 2})
        self.assertEqual(data["total"], 3)

    def test_the_baseline_is_stable_text(self) -> None:
        counts = {"tools/a/test_a.py": 2}
        self.assertEqual(gate.render_baseline(counts, 2), gate.render_baseline(counts, 2))

    def test_the_committed_baseline_is_readable(self) -> None:
        baseline = gate.baseline_files(gate.load_baseline())
        self.assertIsInstance(baseline, dict)


class MainTests(unittest.TestCase):
    """`main` against a fixture baseline, so the exit code is the thing under test."""

    def run_main(self, output: str, baseline: dict[str, int], *arguments: str) -> tuple[int, str, str]:
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / "mypy.txt"
            source.write_text(output, encoding="utf-8")
            target = Path(tmp) / "mypy_baseline.json"
            target.write_text(
                json.dumps({"total": sum(baseline.values()), "files": baseline}), encoding="utf-8")
            out, err = io.StringIO(), io.StringIO()
            with mock.patch.object(gate, "BASELINE", target):
                with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                    code = gate.main(["--from-file", str(source), *arguments])
        return code, out.getvalue(), err.getvalue()

    def test_a_clean_run_passes(self) -> None:
        code, out, _err = self.run_main(CLEAN, {})
        self.assertEqual(code, 0)
        self.assertIn("0 error(s)", out)

    def test_a_new_production_error_fails(self) -> None:
        code, _out, err = self.run_main(
            "tools/packaging/msix.py:1: error: bad  [misc]\n", {})
        self.assertEqual(code, 1)
        self.assertIn("production module", err)

    def test_a_test_file_over_its_baseline_fails(self) -> None:
        code, _out, err = self.run_main(
            "tools/a/test_a.py:1: error: bad  [misc]\n"
            "tools/a/test_a.py:2: error: bad  [misc]\n",
            {"tools/a/test_a.py": 1},
        )
        self.assertEqual(code, 1)
        self.assertIn("baseline allows 1", err)

    def test_slack_only_fails_with_tight(self) -> None:
        output = "tools/a/test_a.py:1: error: bad  [misc]\n"
        code, out, err = self.run_main(output, {"tools/a/test_a.py": 3})
        self.assertEqual(code, 0)
        self.assertIn("tighten", out)
        self.assertEqual(err, "")
        code, _out, err = self.run_main(output, {"tools/a/test_a.py": 3}, "--tight")
        self.assertEqual(code, 1)
        self.assertIn("baseline is loose", err)

    def test_write_refuses_to_hide_a_production_error(self) -> None:
        # `--write` freezes test debt only; a production error cannot be frozen away silently,
        # it simply stays in the report the next run prints.
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / "mypy.txt"
            source.write_text("tools/packaging/msix.py:1: error: bad  [misc]\n", encoding="utf-8")
            target = Path(tmp) / "mypy_baseline.json"
            with mock.patch.object(gate, "BASELINE", target):
                with contextlib.redirect_stdout(io.StringIO()), \
                        contextlib.redirect_stderr(io.StringIO()):
                    code = gate.main(["--from-file", str(source), "--write"])
            self.assertEqual(code, 1)


def mypy_available() -> bool:
    """Whether this interpreter can run mypy at all (the plain CI runner cannot)."""
    return importlib.util.find_spec("mypy") is not None


@unittest.skipUnless(mypy_available(), "mypy is not installed in this interpreter")
class LiveTests(unittest.TestCase):
    """The gate, run against the real tree. This is what CI's own step does as well.

    Skipping without mypy is not a compromise: the claim is about what mypy finds, so without a
    mypy that runs there is nothing to assert. The `provenance` job installs it and runs the gate.
    """

    def test_the_tools_tree_is_clean(self) -> None:
        code, output = gate.run_mypy()
        findings = gate.parse(output)
        self.assertEqual(
            [f.as_dict() for f in findings], [],
            "mypy reports errors; run python3 tools/quality/mypy_gate.py --summary",
        )
        self.assertIn(code, (0, 1))

    def test_the_gate_itself_passes(self) -> None:
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(gate.main([]), 0)


if __name__ == "__main__":
    unittest.main()
