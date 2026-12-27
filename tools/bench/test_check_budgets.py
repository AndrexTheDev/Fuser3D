# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the performance contract gate and its YAML subset parser.

The contract is only worth something if the gate refuses a broken budget file for the right
reason - so most tests here feed deliberately wrong files. The parser is cross-checked against
PyYAML when a Python with PyYAML is available (the toolchain venv), which turns "this is the
subset we need" into a testable claim.
"""

from __future__ import annotations

import contextlib
import io
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any, cast

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "bench"))
sys.path.insert(0, str(ROOT / "tools" / "bench"))

import check_budgets as cb  # noqa: E402
import yaml_subset  # noqa: E402

BUDGETS = ROOT / "bench" / "budgets.yaml"
VENV_PYTHON = ROOT / ".toolchain" / "venv" / "bin" / "python"


def write_budget(tmp: Path, text: str) -> Path:
    path = tmp / "budgets.yaml"
    path.write_text(text, encoding="utf-8")
    return path


MINIMAL = """
meta:
  schema: 1
tiers:
  T0:
    description: "test"
    frame_target_ms: 16.6
scenes:
  default: { tris: 1, notes: "cube" }
budgets:
  - id: frame.idle
    scene: default
    tier: T0
    metric: frame_p95_ms
    budget: 16.6
    ceiling: 20.0
    tolerance_pct: 3
"""


class SubsetParserTest(unittest.TestCase):
    def test_mappings_sequences_and_scalars(self) -> None:
        data = cast("dict[str, Any]", yaml_subset.loads(MINIMAL))
        self.assertEqual(data["meta"]["schema"], 1)
        self.assertEqual(data["tiers"]["T0"]["frame_target_ms"], 16.6)
        self.assertEqual(data["scenes"]["default"], {"tris": 1, "notes": "cube"})
        self.assertEqual(data["budgets"][0]["id"], "frame.idle")

    def test_comments_are_ignored(self) -> None:
        data = cast("dict[str, Any]", yaml_subset.loads("a: 1  # trailing\n# whole line\nb: 'x' # more\n"))
        self.assertEqual(data, {"a": 1, "b": "x"})

    def test_hash_inside_quotes_is_not_a_comment(self) -> None:
        data = cast("dict[str, Any]", yaml_subset.loads('a: "value # not a comment"\n'))
        self.assertEqual(data["a"], "value # not a comment")

    def test_flow_collections_with_quoted_commas(self) -> None:
        data = cast("dict[str, Any]", yaml_subset.loads('a: {x: 1, note: "a, b"}\nb: ["p", "q,r"]\n'))
        self.assertEqual(data["a"], {"x": 1, "note": "a, b"})
        self.assertEqual(data["b"], ["p", "q,r"])

    def test_booleans_and_nulls(self) -> None:
        data = yaml_subset.loads("a: true\nb: False\nc: null\nd: ~\n")
        self.assertEqual(data, {"a": True, "b": False, "c": None, "d": None})

    def test_duplicate_keys_are_refused(self) -> None:
        with self.assertRaises(yaml_subset.YamlSubsetError):
            yaml_subset.loads("a: 1\na: 2\n")

    def test_unsupported_constructs_are_refused_not_guessed(self) -> None:
        for text in ("a: &anchor 1\n", "a: |\n  block\n", "a:\n  - 1\n\t- 2\n"):
            with self.subTest(text=text):
                with self.assertRaises(yaml_subset.YamlSubsetError):
                    yaml_subset.loads(text)

    def test_compact_mapping_after_colon_is_refused(self) -> None:
        # This exact mistake shipped in bench/budgets.yaml: PyYAML rejected the file at that
        # line while a lenient parser read it happily. One file, two readers, one trap.
        with self.assertRaises(yaml_subset.YamlSubsetError):
            yaml_subset.loads('scene:{ tris: 1 }\n')

    def test_empty_document(self) -> None:
        self.assertEqual(yaml_subset.loads("# only a comment\n"), {})


@unittest.skipUnless(VENV_PYTHON.is_file(), "toolchain venv not available")
class PyyamlAgreementTest(unittest.TestCase):
    def test_the_real_file_parses_identically(self) -> None:
        # PyYAML lives in the toolchain venv; asking it for JSON makes the comparison exact.
        available = subprocess.run(
            [str(VENV_PYTHON), "-c", "import yaml"], capture_output=True, timeout=60,
            check=False,
        )
        if available.returncode != 0:
            self.skipTest("PyYAML not installed in the toolchain venv")
        probe = (
            "import json,sys,yaml;"
            "print(json.dumps(yaml.safe_load(open(sys.argv[1], encoding='utf-8'))))"
        )
        # A parse error here is a defect in budgets.yaml, not a reason to skip: this file is
        # read by editors, CI and PyYAML, so it has to be YAML and not "YAML-ish".
        parsed = subprocess.run(
            [str(VENV_PYTHON), "-c", probe, str(BUDGETS)],
            capture_output=True, text=True, timeout=60,
            check=False,
        )
        self.assertEqual(parsed.returncode, 0, parsed.stderr[-2000:])
        reference = json.loads(parsed.stdout)
        ours = yaml_subset.loads(BUDGETS.read_text(encoding="utf-8"))
        self.assertEqual(ours, reference)


class ContractTest(unittest.TestCase):
    def test_the_repository_contract_is_coherent(self) -> None:
        self.assertEqual(cb.validate(cb.load()), [])

    def run_quiet(self, args: list[str]) -> tuple[int, str]:
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = cb.main(args)
        return code, out.getvalue() + err.getvalue()

    def test_check_mode_on_the_repository(self) -> None:
        code, output = self.run_quiet(["--check"])
        self.assertEqual(code, 0, output)
        self.assertIn("15 budgets", output)

    def test_report_lists_every_budget(self) -> None:
        code, output = self.run_quiet(["--report"])
        self.assertEqual(code, 0)
        self.assertIn("frame.orbit.1m", output)
        self.assertIn("allocations.hot_path", output)

    def test_zero_budget_is_allowed(self) -> None:
        # "zero allocations per frame" is the strongest statement a budget can make; a gate that
        # rejects it would force the team to write a lie.
        data = yaml_subset.loads(MINIMAL.replace("budget: 16.6", "budget: 0")
                                 .replace("ceiling: 20.0", "ceiling: 64")
                                 .replace("tolerance_pct: 3", "tolerance_pct: 0"))
        self.assertEqual(cb.validate(data), [])

    def test_ceiling_must_exceed_budget(self) -> None:
        data = yaml_subset.loads(MINIMAL.replace("ceiling: 20.0", "ceiling: 10.0"))
        problems = cb.validate(data)
        self.assertTrue(any("ceiling" in problem for problem in problems), problems)

    def test_absurd_ceiling_is_refused(self) -> None:
        data = yaml_subset.loads(MINIMAL.replace("ceiling: 20.0", "ceiling: 900"))
        problems = cb.validate(data)
        self.assertTrue(any("4x" in problem for problem in problems), problems)

    def test_duplicate_ids_are_refused(self) -> None:
        text = MINIMAL + MINIMAL.split("budgets:\n", 1)[1].replace(
            "  - id: frame.idle", "  - id: frame.idle"
        )
        data = yaml_subset.loads(text)
        problems = cb.validate(data)
        self.assertTrue(any("duplicate" in problem for problem in problems), problems)

    def test_unknown_scene_and_tier_are_refused(self) -> None:
        data = yaml_subset.loads(MINIMAL.replace("scene: default", "scene: nowhere"))
        self.assertTrue(any("unknown scene" in problem for problem in cb.validate(data)))
        data = yaml_subset.loads(MINIMAL.replace("tier: T0\n    metric", "tier: T9\n    metric"))
        self.assertTrue(any("unknown tier" in problem for problem in cb.validate(data)))

    def test_tolerance_bounds(self) -> None:
        for tolerance, expected_problem in (("-1", True), ("80", True), ("0", False), ("50", False)):
            with self.subTest(tolerance=tolerance):
                data = yaml_subset.loads(
                    MINIMAL.replace("tolerance_pct: 3", f"tolerance_pct: {tolerance}")
                )
                problems = cb.validate(data)
                self.assertEqual(any("tolerance_pct" in p for p in problems), expected_problem)

    def test_missing_field_is_named(self) -> None:
        data = yaml_subset.loads(MINIMAL.replace("    metric: frame_p95_ms\n", ""))
        problems = cb.validate(data)
        self.assertTrue(any("missing metric" in problem for problem in problems), problems)


class ResultsTest(unittest.TestCase):
    def setUp(self) -> None:
        self.budgets = cb.load()

    def result(self, **overrides) -> dict:
        base = {
            "tier": "T0",
            "scene": "grid_1m",
            "build": "0.2.0+git.abc1234",
            "samples": 3,
            "frame_ms": {"p50": 15.1, "p95": 16.4, "max": 21.9},
        }
        base.update(overrides)
        return base

    def test_within_budget(self) -> None:
        verdicts = cb.compare(self.result(), self.budgets)
        self.assertTrue(verdicts)
        # `all(...)` around a generator is always true; the generator belongs inside it, and
        # when it was outside this assertion could never fail.
        self.assertTrue(all(not v.failed for v in verdicts))
        self.assertTrue(any(v.state == "ok" for v in verdicts))

    def test_over_budget_is_a_warning_not_a_failure(self) -> None:
        verdicts = cb.compare(self.result(frame_ms={"p95": 18.0}), self.budgets)
        states = {v.entry.id: v.state for v in verdicts}
        self.assertEqual(states["frame.orbit.1m"], "over budget")

    def test_over_ceiling_fails(self) -> None:
        verdicts = cb.compare(self.result(frame_ms={"p95": 25.0}), self.budgets)
        states = {v.entry.id: v.state for v in verdicts}
        self.assertEqual(states["frame.orbit.1m"], "over ceiling")
        self.assertTrue(any(v.failed for v in verdicts))

    def test_regression_beyond_tolerance_fails(self) -> None:
        baseline = self.result(frame_ms={"p95": 14.0})
        current = self.result(frame_ms={"p95": 15.0})  # +7.1 %, tolerance is 3 %
        verdicts = cb.compare(current, self.budgets, baseline)
        states = {v.entry.id: v.state for v in verdicts}
        self.assertEqual(states["frame.orbit.1m"], "regression")

    def test_regression_within_tolerance_passes(self) -> None:
        baseline = self.result(frame_ms={"p95": 16.0})
        current = self.result(frame_ms={"p95": 16.3})  # +1.9 %, tolerance 3 %
        verdicts = cb.compare(current, self.budgets, baseline)
        states = {v.entry.id: v.state for v in verdicts}
        self.assertEqual(states["frame.orbit.1m"], "ok")

    def test_unmeasured_metrics_are_reported_not_passed(self) -> None:
        verdicts = cb.compare(self.result(), self.budgets)
        not_measured = [v.entry.id for v in verdicts if v.state == "not measured"]
        # The result file describes grid_1m, so only that scene's budgets are judged - and of
        # those, undo and allocation counts are missing from the sample.
        self.assertIn("undo.100k", not_measured)
        self.assertIn("allocations.hot_path", not_measured)

    def test_other_scenes_are_not_judged(self) -> None:
        verdicts = cb.compare(self.result(scene="city_5m"), self.budgets)
        self.assertTrue(all(v.entry.scene == "city_5m" for v in verdicts))
        self.assertNotIn("frame.orbit.1m", {v.entry.id for v in verdicts})

    def test_path_lookup(self) -> None:
        self.assertEqual(cb.measured_value(self.result(), "frame_p95_ms"), 16.4)
        self.assertIsNone(cb.measured_value(self.result(), "rss_mb"))
        self.assertEqual(cb.measured_value({"rss_mb": 300}, "rss_mb"), 300.0)
        self.assertIsNone(cb.measured_value({"rss_mb": "300"}, "rss_mb"))

    def test_cli_results_exit_codes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            ok_path = Path(tmp) / "ok.json"
            ok_path.write_text(json.dumps(self.result()), encoding="utf-8")
            code, output = self.run_quiet(["--results", str(ok_path)])
            self.assertEqual(code, 0, output)
            self.assertIn("within contract", output)

            bad_path = Path(tmp) / "bad.json"
            bad_path.write_text(json.dumps(self.result(frame_ms={"p95": 25.0})), encoding="utf-8")
            code, output = self.run_quiet(["--results", str(bad_path)])
            self.assertEqual(code, 1)
            self.assertIn("failed", output)

            warn_path = Path(tmp) / "warn.json"
            warn_path.write_text(
                json.dumps(self.result(frame_ms={"p95": 18.0})), encoding="utf-8"
            )
            code, _ = self.run_quiet(["--results", str(warn_path)])
            self.assertEqual(code, 0, "over budget is a warning unless --strict")
            code, _ = self.run_quiet(["--results", str(warn_path), "--strict"])
            self.assertEqual(code, 1)

    def run_quiet(self, args: list[str]) -> tuple[int, str]:
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = cb.main(args)
        return code, out.getvalue() + err.getvalue()

    def test_result_for_an_unknown_tier_is_an_error(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "t9.json"
            path.write_text(json.dumps(self.result(tier="T9")), encoding="utf-8")
            code, output = self.run_quiet(["--results", str(path)])
            self.assertEqual(code, 2)
            self.assertIn("no budget applies", output)

    def test_broken_budget_file_is_named(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = write_budget(Path(tmp), "meta:\n  schema: 2\n")
            code, output = self.run_quiet(["--check", "--budgets", str(path)])
            self.assertEqual(code, 1)
            self.assertIn("schema", output)


if __name__ == "__main__":
    unittest.main()
