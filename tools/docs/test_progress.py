# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the progress estimate: the roadmap stays the yardstick, the probes stay honest."""

from __future__ import annotations

import io
import json
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import progress  # noqa: E402


def empty_root() -> Path:
    return Path(tempfile.mkdtemp(prefix="progress-"))


class TableTest(unittest.TestCase):
    """The §1.1 table is a measurement, not a memory: `--write` derives it, `--check` compares it."""

    def test_rows_are_parsed_with_the_german_decimal_comma(self) -> None:
        values = progress.parse_documented("| M6 | Sculper Shell (UI-Draw) | 120 | 68,0 | **56,7 %** |")
        self.assertEqual(values, (120.0, 68.0, 56.7))

    def test_the_total_row_is_parsed_too(self) -> None:
        values = progress.parse_documented("| | **gesamt** | **622** | **223,0** | **35,9 %** |")
        self.assertEqual(values, (622.0, 223.0, 35.9))

    def test_a_line_that_is_not_a_row_yields_nothing(self) -> None:
        self.assertIsNone(progress.parse_documented("| ID | Meilenstein | Gewicht |"))
        self.assertIsNone(progress.parse_documented("Ein Satz über Prozentzahlen."))

    def test_the_committed_table_matches_a_fresh_run(self) -> None:
        self.assertEqual(progress.table_drift(), [])

    def test_a_stale_row_is_reported(self) -> None:
        roadmap = Path(tempfile.mkdtemp(prefix="progress-table-")) / "08-roadmap.md"
        roadmap.write_text(
            "| M6 | Sculper Shell (UI-Draw) | 120 | 30,0 | **25,0 %** |\n"
            "| | **gesamt** | **622** | **191,0** | **30,7 %** |\n",
            encoding="utf-8")
        problems = progress.table_drift(roadmap)
        self.assertTrue(any("M6" in problem for problem in problems), problems)
        self.assertTrue(any("total" in problem for problem in problems), problems)

    def test_write_rewrites_the_rows_from_the_plan(self) -> None:
        roadmap = Path(tempfile.mkdtemp(prefix="progress-write-")) / "08-roadmap.md"
        roadmap.write_text(
            "| M0 | Research & Architektur | 6 | 0,0 | **0,0 %** |\n"
            "| | **gesamt** | **622** | **0,0** | **0,0 %** |\n",
            encoding="utf-8")
        changed = progress.write_table(roadmap)
        self.assertEqual(len(changed), 2)
        text = roadmap.read_text(encoding="utf-8")
        self.assertIn("| M0 | Research & Architektur | 6 | 6,0 | **100,0 %** |", text)
        self.assertIn("**622**", text)
        claimed, total = progress.documented_table(roadmap)
        self.assertEqual(claimed["M0"], (6.0, 6.0, 100.0))
        self.assertIsNotNone(total)
        # The fixture has two rows out of nine, so `table_drift` still reports the missing ones -
        # that is the check working, not a failure of the writer.
        self.assertTrue(any("M1: missing" in problem for problem in progress.table_drift(roadmap)))


class RoadmapTest(unittest.TestCase):
    def test_the_roadmap_is_read_from_its_overview_table(self) -> None:
        roadmap = progress.roadmap_milestones()
        self.assertEqual(len(roadmap), 9)
        self.assertEqual(roadmap["M0"], (3, 2))
        self.assertEqual(roadmap["M3"], (16, 5))
        self.assertEqual(roadmap["M8"], (12, 8))

    def test_g1_is_not_part_of_the_application_estimate(self) -> None:
        # The legal review has no team size and no code; counting it would inflate the total.
        self.assertNotIn("G1", progress.roadmap_milestones())
        self.assertNotIn("G1", [milestone.id for milestone in progress.PLAN])

    def test_every_milestone_in_the_plan_exists_in_the_roadmap(self) -> None:
        roadmap = progress.roadmap_milestones()
        for milestone in progress.PLAN:
            self.assertIn(milestone.id, roadmap)


class WeightTest(unittest.TestCase):
    def test_deliverable_weights_add_up_to_weeks_times_team(self) -> None:
        # This is the invariant that keeps the percentage anchored to the roadmap: if a milestone
        # grows a deliverable without the roadmap moving, the estimate is no longer comparable.
        self.assertEqual(progress.weight_mismatches(), [])

    def test_every_milestone_has_a_positive_weight(self) -> None:
        for milestone in progress.PLAN:
            self.assertGreater(milestone.weight, 0, milestone.id)
            self.assertGreater(milestone.estimated, 0, milestone.id)

    def test_a_changed_roadmap_is_reported_as_a_mismatch(self) -> None:
        roadmap = Path(tempfile.mkdtemp(prefix="roadmap-")) / "08-roadmap.md"
        text = progress.ROADMAP.read_text(encoding="utf-8")
        roadmap.write_text(text.replace("| 16 Wo | 5 |", "| 20 Wo | 5 |"), encoding="utf-8")
        problems = progress.weight_mismatches(roadmap)
        self.assertTrue(problems)
        self.assertIn("M3", problems[0])

    def test_missing_milestones_are_reported(self) -> None:
        roadmap = Path(tempfile.mkdtemp(prefix="roadmap-")) / "08-roadmap.md"
        roadmap.write_text("| **M0** | x | 3 Wo | 2 | y |\n", encoding="utf-8")
        problems = progress.weight_mismatches(roadmap)
        self.assertTrue(any(problem.startswith("M1") for problem in problems), problems)


class ProbeTest(unittest.TestCase):
    def test_an_empty_tree_has_no_completed_deliverable(self) -> None:
        root = Path(tempfile.mkdtemp(prefix="probes-"))
        for milestone in progress.PLAN:
            for item in milestone.deliverables:
                self.assertFalse(item.done(root), item.name)

    def test_a_deliverable_needs_every_probe_not_just_one(self) -> None:
        root = Path(tempfile.mkdtemp(prefix="probes-"))
        item = progress.PLAN[1].deliverables[0]  # upstream lock + presets
        (root / item.probes[0]).parent.mkdir(parents=True, exist_ok=True)
        (root / item.probes[0]).touch()
        self.assertFalse(item.done(root))
        (root / item.probes[1]).write_text("{}", encoding="utf-8")
        self.assertTrue(item.done(root))

    def test_the_repository_scores_what_it_has(self) -> None:
        summary = progress.summarise()
        self.assertGreater(summary["percent"], 0.0)
        self.assertLess(summary["percent"], 100.0)
        by_id = {milestone["id"]: milestone for milestone in summary["milestones"]}
        self.assertEqual(by_id["M0"]["percent"], 100.0)
        self.assertEqual(by_id["M6"]["percent"], 100.0)
        # M5 is the geometry pipeline plus shading: the pipeline and the LOD chain are done, the
        # shader half and the target benchmark are not. M8 has not started at all. Both facts are
        # what this gate exists to keep apart - and the upper bound moves as the milestone grows,
        # which is the point: a gate that never changes is a gate nobody reads.
        self.assertGreater(by_id["M5"]["percent"], 0.0)
        self.assertLess(by_id["M5"]["percent"], 100.0)
        self.assertEqual(by_id["M8"]["percent"], 0.0)

    def test_the_total_is_the_weighted_sum_not_a_mean_of_percentages(self) -> None:
        summary = progress.summarise()
        expected = 100.0 * summary["done_weight"] / summary["total_weight"]
        self.assertAlmostEqual(summary["percent"], expected, places=1)

    def test_probes_name_files_not_directories(self) -> None:
        # A directory probe is a false positive waiting to happen: creating `sculper/rhi/` for one
        # file would have marked "RHI abstraction" as done. Every probe names a file.
        for milestone in progress.PLAN:
            for item in milestone.deliverables:
                for probe in item.probes:
                    self.assertIn(".", Path(probe).name, f"{milestone.id}: {probe}")

    def test_a_deliverable_without_probes_is_never_done(self) -> None:
        # `all([])` is True - without the guard, a line with no artifact would be credited the
        # moment somebody typed it into the plan, and the number would go up for nothing.
        item = progress.Deliverable("nichts", 5.0, ())
        self.assertFalse(item.done(progress.ROOT))

    def test_every_deliverable_explains_what_proves_it(self) -> None:
        for milestone in progress.PLAN:
            for item in milestone.deliverables:
                self.assertTrue(item.probes, item.name)
                self.assertGreater(item.weight, 0, item.name)


class RenderTest(unittest.TestCase):
    def test_the_table_contains_every_milestone_and_the_total(self) -> None:
        text = progress.render(progress.summarise())
        for milestone in progress.PLAN:
            self.assertIn(milestone.id, text)
        self.assertIn("gesamt", text)
        self.assertIn("Personenwochen", text)

    def test_pending_deliverables_are_visible_as_such(self) -> None:
        text = progress.render(progress.summarise())
        self.assertIn("[ ] Fork-Bootstrap", text)
        self.assertIn("[x] Dokumente 00-12", text)


class CommandLineTest(unittest.TestCase):
    def _run(self, arguments: list[str]) -> tuple[int, str]:
        buffer = io.StringIO()
        with redirect_stdout(buffer):
            code = progress.main(arguments)
        return code, buffer.getvalue()

    def test_check_mode_confirms_the_estimate_matches_the_roadmap(self) -> None:
        code, output = self._run(["--check"])
        self.assertEqual(code, 0)
        self.assertIn("matches the roadmap", output)

    def test_json_output_is_consistent(self) -> None:
        code, output = self._run(["--json"])
        self.assertEqual(code, 0)
        parsed = json.loads(output)
        self.assertAlmostEqual(
            parsed["percent"], 100.0 * parsed["done_weight"] / parsed["total_weight"], places=1
        )
        self.assertEqual(len(parsed["milestones"]), len(progress.PLAN))

    def test_the_plain_table_ends_with_the_total(self) -> None:
        code, output = self._run([])
        self.assertEqual(code, 0)
        self.assertIn("gesamt", output)
        self.assertNotIn("{", output)


if __name__ == "__main__":
    unittest.main()
