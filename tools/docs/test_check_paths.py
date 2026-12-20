# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the command checker.

The gate exists because of a concrete failure: two documents instructed the reader to run
`bench/run_bench.py` and `bench/check_budgets.py` for several commits while neither existed. The
tests therefore concentrate on the two things that matter - a missing program is reported, and a
planned entry both suppresses the report and cannot outlive its own delivery.
"""

from __future__ import annotations

import contextlib
import io
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "docs"))

import check_paths as cp  # noqa: E402


class CommandExtractionTest(unittest.TestCase):
    def test_interpreter_takes_the_next_argument(self) -> None:
        self.assertEqual(cp._command_positions("python3 tools/x.py --flag"), ["tools/x.py"])
        self.assertEqual(cp._command_positions("python -m unittest discover"), [])

    def test_direct_invocation(self) -> None:
        self.assertEqual(cp._command_positions("./scripts/build.sh --fast"), ["./scripts/build.sh"])
        self.assertEqual(cp._command_positions("tools/toolchain/bootstrap.sh"), [
            "tools/toolchain/bootstrap.sh"
        ])

    def test_make_directory(self) -> None:
        self.assertEqual(cp._command_positions("make -C sculper/tests test"), ["sculper/tests"])
        self.assertEqual(cp._command_positions("make"), [])

    def test_environment_tools_are_not_repo_paths(self) -> None:
        for line in ("cmake -S . -B build", "git push origin main", "zig c++ -target x86_64",
                     "echo done", "pip install pyyaml"):
            with self.subTest(line=line):
                self.assertEqual(cp._command_positions(line), [])

    def test_prompt_and_comments_are_stripped(self) -> None:
        self.assertEqual(cp._command_positions("$ python3 bench/run_bench.py"), [
            "bench/run_bench.py"
        ])
        self.assertEqual(cp._command_positions("# python3 nope.py"), [])

    def test_bare_script_name_counts(self) -> None:
        self.assertEqual(cp._command_positions("bootstrap.sh"), ["bootstrap.sh"])

    def test_placeholders_are_not_paths(self) -> None:
        self.assertEqual(cp._command_positions("sculper --bench {scene}"), [])
        self.assertEqual(cp._command_positions("python3 {script}"), [])


class CodeScanTest(unittest.TestCase):
    def test_fenced_blocks_and_inline_commands(self) -> None:
        text = textwrap.dedent(
            """
            Text with `./tools/x.py --check` inline.

            ```bash
            python3 bench/check_budgets.py --check
            cmake -S . -B build
            ```
            """
        )
        tokens = [token for _, token in cp.code_paths(text)]
        self.assertIn("./tools/x.py", tokens)
        self.assertIn("bench/check_budgets.py", tokens)
        self.assertNotIn("build", tokens)


class GateTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.planned = self.root / "docs" / "planned-paths.txt"
        self.planned.parent.mkdir(parents=True, exist_ok=True)
        self.planned.write_text("# none yet\n", encoding="utf-8")

    def write(self, name: str, text: str) -> Path:
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(textwrap.dedent(text), encoding="utf-8")
        return path

    def test_missing_command_is_reported_with_line(self) -> None:
        self.write("README.md", """
            # Doc

            ```bash
            python3 bench/run_bench.py --tier T0
            ```
            """)
        problems = cp.check(self.root, self.planned)
        self.assertEqual(len(problems), 1)
        self.assertIn("bench/run_bench.py", problems[0])
        self.assertIn("README.md:5", problems[0])  # the line of the command, not of the fence

    def test_existing_command_passes(self) -> None:
        self.write("bench/check_budgets.py", "print('hi')\n")
        self.write("README.md", """
            ```bash
            python3 bench/check_budgets.py --check
            ```
            """)
        self.assertEqual(cp.check(self.root, self.planned), [])

    def test_bare_name_resolves_anywhere_in_the_tree(self) -> None:
        self.write("tools/build/pin_deps.py", "print('hi')\n")
        self.write("docs/08-roadmap.md", """
            ```bash
            pin_deps.py --verify
            ```
            """)
        self.assertEqual(cp.check(self.root, self.planned), [])

    def test_planned_entry_suppresses_the_report(self) -> None:
        self.write("README.md", """
            ```bash
            python3 bench/run_bench.py --tier T0
            ```
            """)
        self.planned.write_text(
            "bench/run_bench.py M2 orchestrates the application, which does not exist yet\n",
            encoding="utf-8",
        )
        self.assertEqual(cp.check(self.root, self.planned), [])

    def test_stale_entry_is_an_error(self) -> None:
        self.write("bench/run_bench.py", "print('now it exists')\n")
        self.write("README.md", """
            ```bash
            python3 bench/run_bench.py --tier T0
            ```
            """)
        self.planned.write_text(
            "bench/run_bench.py M2 orchestrates the application\n", encoding="utf-8"
        )
        problems = cp.check(self.root, self.planned)
        self.assertEqual(len(problems), 1)
        self.assertIn("exists now", problems[0])

    def test_unreferenced_entry_is_an_error(self) -> None:
        self.planned.write_text(
            "ghost/tool.py M3 nobody mentions this any more\n", encoding="utf-8"
        )
        problems = cp.check(self.root, self.planned)
        self.assertTrue(any("not referenced" in problem for problem in problems), problems)

    def test_entries_need_a_reason(self) -> None:
        self.planned.write_text("ghost/tool.py M3\n", encoding="utf-8")
        with self.assertRaises(SystemExit):
            cp.check(self.root, self.planned)


class RepositoryTest(unittest.TestCase):
    def test_the_repository_passes(self) -> None:
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = cp.main(["--root", str(ROOT)])
        self.assertEqual(code, 0, out.getvalue() + err.getvalue())
        self.assertIn("commands ok", out.getvalue())

    def test_every_planned_entry_is_still_planned(self) -> None:
        planned = cp.PlannedList.load(ROOT / "docs" / "planned-paths.txt")
        self.assertTrue(planned.entries, "the list is the record of what is promised")
        for entry in planned.entries:
            with self.subTest(entry=entry.path):
                self.assertTrue(entry.reason, "a promise without a reason is a wish")
                self.assertTrue(
                    entry.milestone in cp.NOT_A_PATH or entry.milestone.startswith("M"),
                    f"{entry.path}: milestone must be a category or M<n>, got {entry.milestone}",
                )


if __name__ == "__main__":
    unittest.main()
