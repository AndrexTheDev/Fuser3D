# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the check-count gate.

The tool exists because a documented number went stale twice. So the tests are about the two
things that decide whether it can catch that: does it read the number the binary prints, and does
it compare the right text in the right document. A binary that prints nothing is a failure, not a
zero - "we measured nothing" and "we measured nothing to be wrong" are different claims.
"""

from __future__ import annotations

import importlib.util
import io
import contextlib
import os
import stat
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any, cast

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location(
    "check_counts", ROOT / "tools" / "docs" / "check_counts.py")
assert SPEC and SPEC.loader
module = importlib.util.module_from_spec(SPEC)
sys.modules["check_counts"] = module
SPEC.loader.exec_module(module)
# A module loaded by hand is a `ModuleType` to a type checker, which knows none of its attributes;
# the loader below is the annotation that says "this really is the gate module".
check_counts = cast(Any, module)


def write_script(path: Path, text: str) -> Path:
    path.write_text(text, encoding="utf-8")
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    return path


class BuildDirectoryTest(unittest.TestCase):
    def test_explicit_directory_wins(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(check_counts.find_build_dir(Path(tmp)), Path(tmp))

    def test_explicit_directory_that_does_not_exist_is_none(self) -> None:
        self.assertIsNone(check_counts.find_build_dir(Path("/does/not/exist")))

    def test_environment_variable_is_honoured(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            previous = os.environ.get("SCULPER_TEST_BUILD_DIR")
            os.environ["SCULPER_TEST_BUILD_DIR"] = tmp
            try:
                self.assertEqual(check_counts.find_build_dir(None), Path(tmp))
            finally:
                if previous is None:
                    os.environ.pop("SCULPER_TEST_BUILD_DIR", None)
                else:
                    os.environ["SCULPER_TEST_BUILD_DIR"] = previous


class ReadingTest(unittest.TestCase):
    def test_reads_the_last_counter_in_the_output(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            binary = write_script(Path(tmp) / "test_x",
                                  "#!/bin/sh\necho '  first line'\necho '  42 checks, 0 failure(s)'\n")
            measured = check_counts.run_suite(binary)
            self.assertEqual(measured.checks, 42)
            self.assertEqual(measured.error, "")

    def test_a_single_check_is_still_a_check(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            binary = write_script(Path(tmp) / "test_x", "#!/bin/sh\necho '1 check ok'\n")
            self.assertEqual(check_counts.run_suite(binary).checks, 1)

    def test_no_counter_is_none_not_zero(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            binary = write_script(Path(tmp) / "test_x",
                                  "#!/bin/sh\necho 'all static_asserts hold'\n")
            self.assertIsNone(check_counts.run_suite(binary).checks)

    def test_a_failing_binary_is_reported_even_with_a_number(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            binary = write_script(Path(tmp) / "test_x",
                                  "#!/bin/sh\necho '  7 checks, 1 failure(s)'\nexit 1\n")
            measured = check_counts.run_suite(binary)
            self.assertEqual(measured.checks, 7)
            self.assertEqual(measured.error, "exited 1")

    def test_a_suite_killed_by_the_os_is_run_again(self) -> None:
        # A shared runner can kill a suite for memory. That is not a check that drifted, so the first
        # kill is retried; the second one is reported, because a gate that guesses is worse than one
        # that says "I could not".
        with tempfile.TemporaryDirectory() as tmp:
            marker = Path(tmp) / "killed"
            binary = write_script(
                Path(tmp) / "test_x",
                "#!/bin/sh\n"
                f'if [ ! -f "{marker}" ]; then\n'
                f'  : > "{marker}"\n'
                "  kill -9 $$\n"
                "fi\n"
                "echo '  12 checks, 0 failure(s)'\n",
            )
            measured = check_counts.run_suite(binary)
            self.assertEqual(measured.checks, 12)
            self.assertEqual(measured.error, "")
            self.assertTrue(marker.is_file())  # the first attempt really did get killed

    def test_a_suite_that_is_always_killed_is_a_problem(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            counter = Path(tmp) / "attempts"
            binary = write_script(
                Path(tmp) / "test_x",
                "#!/bin/sh\n"
                f'echo x >> "{counter}"\n'
                "echo '  3 checks, 0 failure(s)'\n"
                "kill -9 $$\n",
            )
            measured = check_counts.run_suite(binary)
            self.assertEqual(measured.checks, 3)
            self.assertIn("killed by the OS", measured.error)
            self.assertEqual(len(counter.read_text().split()), 2)  # two attempts, not an endless loop

    def test_a_crash_is_not_retried(self) -> None:
        # SIGSEGV is a bug: retrying it would turn a crash into a slow crash.
        with tempfile.TemporaryDirectory() as tmp:
            counter = Path(tmp) / "attempts"
            binary = write_script(
                Path(tmp) / "test_x",
                "#!/bin/sh\n"
                f'echo x >> "{counter}"\n'
                "echo '  5 checks, 0 failure(s)'\n"
                "exit 139\n",
            )
            measured = check_counts.run_suite(binary)
            self.assertEqual(measured.error, "exited 139")
            self.assertEqual(len(counter.read_text().split()), 1)

    def test_the_counter_comes_from_stderr_too(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            binary = write_script(Path(tmp) / "test_x",
                                  "#!/bin/sh\necho '  9 checks' >&2\n")
            self.assertEqual(check_counts.run_suite(binary).checks, 9)


class MeasureTest(unittest.TestCase):
    def test_a_missing_binary_is_a_problem(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            measured, problems = check_counts.measure(Path(tmp))
            self.assertEqual(measured, [])
            self.assertTrue(any("not built" in problem for problem in problems))

    def test_the_label_table_and_the_sources_agree(self) -> None:
        # This is the test that stops the tool from silently measuring 16 of 17 suites: a new
        # test_*.cc must be added to the table, and a deleted one must be removed from it.
        sources = set(check_counts.test_sources())
        known = {name for name, _ in check_counts.LABELS} | check_counts.NO_COUNT
        self.assertEqual(sources - known, set(), "suite without a label")
        self.assertEqual(known - sources, set(), "label without a suite")

    def test_the_documented_order_is_the_order_of_the_table(self) -> None:
        names = [name for name, _ in check_counts.LABELS]
        self.assertEqual(names[0], "test_quality_governor")
        # The table ends where the newest suite was appended - the point of the assertion is that the
        # order is *stable*, not that a particular suite is last forever.
        self.assertEqual(names[-1], "test_app")
        self.assertEqual(len(names), len(set(names)))


class RowTest(unittest.TestCase):
    def test_row_uses_the_table_order_and_german_separators(self) -> None:
        measured = [check_counts.Measured(name, index)
                    for index, (name, _) in enumerate(check_counts.LABELS, start=1)]
        row = check_counts.expected_row(measured)
        count = len(check_counts.LABELS)
        # Through the same formatter the row uses: hard-coding the plain sum passed only while the
        # table stayed under a thousand checks, and the forty-fifth suite pushed it over ("1.035").
        total = check_counts.de(sum(range(1, count + 1)))
        self.assertTrue(row.startswith(f"{total} Checks (Governor 1, "))
        # By position, not by arithmetic on the table length: "third from the end" broke the moment a
        # suite was appended after the one the assertion was written for.
        position = {name: index for index, (name, _) in enumerate(check_counts.LABELS, start=1)}
        self.assertIn(f"Theme-Zuordnung {position['test_btheme_assignments']}", row)
        self.assertIn(f"Update-Oberfläche {position['test_update_surface']}", row)
        self.assertIn(f"Selbstprüfung {count})", row)

    def test_a_suite_without_a_counter_is_not_in_the_sum(self) -> None:
        measured = [check_counts.Measured("test_quality_governor", 5),
                    check_counts.Measured("test_btheme_offsets", None)]
        self.assertEqual(check_counts.expected_row(measured), "5 Checks (Governor 5)")

    def test_german_separators(self) -> None:
        self.assertEqual(check_counts.de(4049), "4.049")
        self.assertEqual(check_counts.de(99), "99")


class DocumentsTest(unittest.TestCase):
    """`main()` against a temporary copy of the three documents it reads."""

    def setUp(self) -> None:
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.build = Path(self.directory.name) / "build"
        self.build.mkdir()
        for name, _ in check_counts.LABELS:
            write_script(self.build / name, "#!/bin/sh\necho '  10 checks'\n")
        self.qa = Path(self.directory.name) / "qa.md"
        self.readme = Path(self.directory.name) / "README.md"
        self.roadmap = Path(self.directory.name) / "roadmap.md"
        self.qa.write_text("| C++-Kern | 999 Checks (old) | `make` |\n", encoding="utf-8")
        self.readme.write_text("> 999 C++-Checks und CI-Gates.\n", encoding="utf-8")
        self.roadmap.write_text(
            "Batches über Farbe/Radius/Layer mit Scissor. 999 Checks, keine Allokation\n",
            encoding="utf-8")
        self.saved = (check_counts.QA_DOC, check_counts.README, check_counts.ROADMAP)
        check_counts.QA_DOC, check_counts.README, check_counts.ROADMAP = (
            self.qa, self.readme, self.roadmap)
        self.addCleanup(self.restore)

    def restore(self) -> None:
        check_counts.QA_DOC, check_counts.README, check_counts.ROADMAP = self.saved

    def run_main(self, *arguments: str) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = check_counts.main(["--build-dir", str(self.build), *arguments])
        return code, out.getvalue(), err.getvalue()

    def test_stale_numbers_are_drift(self) -> None:
        code, _out, err = self.run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("drift", err)
        self.assertIn("qa.md", err)
        self.assertIn("README.md", err)

    def expected_row(self) -> str:
        # Computed from the label table, not written out: every new suite used to break this test
        # for a reason that has nothing to do with the thing it is testing.
        labels = ", ".join(f"{label} 10" for _name, label in check_counts.LABELS)
        return f"| C++-Kern | {10 * len(check_counts.LABELS)} Checks ({labels}) | `make` |"

    def test_write_then_check_is_green(self) -> None:
        code, _out, err = self.run_main("--write")
        self.assertEqual(code, 0, err)
        self.assertEqual(self.qa.read_text(encoding="utf-8").strip(), self.expected_row())
        self.assertIn(f"{10 * len(check_counts.LABELS)} C++-Checks",
                      self.readme.read_text(encoding="utf-8"))
        self.assertIn("Scissor. 10 Checks", self.roadmap.read_text(encoding="utf-8"))
        code, out, err = self.run_main("--check")
        self.assertEqual(code, 0, err)
        self.assertIn(f"{10 * len(check_counts.LABELS)} checks", out)

    def test_write_twice_is_not_a_problem(self) -> None:
        """The second `--write` changes nothing - and changing nothing is not a failure.

        The tool used to compare "did the file change" with "did the pattern match", so a suite
        whose number stayed the same produced `problem: the number pattern no longer matches` on
        every second run. A gate that cries wolf on a no-op gets ignored within a week.
        """
        self.assertEqual(self.run_main("--write")[0], 0)
        code, out, err = self.run_main("--write")
        self.assertEqual(code, 0, err)
        self.assertNotIn("problem:", err)
        self.assertIn("wrote:", out)

    def test_a_removed_row_is_reported_rather_than_ignored(self) -> None:
        self.qa.write_text("no table here\n", encoding="utf-8")
        self.readme.write_text("> 170 C++-Checks\n", encoding="utf-8")
        code, _out, err = self.run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("C++-Kern row is gone", err)

    def test_a_failing_binary_makes_the_check_red(self) -> None:
        write_script(self.build / "test_text", "#!/bin/sh\necho '  10 checks'\nexit 3\n")
        code, _out, err = self.run_main("--check")
        self.assertEqual(code, 1)
        self.assertIn("exited 3", err)


if __name__ == "__main__":
    unittest.main()
