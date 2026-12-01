# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the environment recipe: what is missing, in what order, and what still breaks."""

from __future__ import annotations

import io
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parent))

import restore  # noqa: E402


def tree(*paths: str) -> Path:
    """A throwaway repository root containing exactly `paths`."""
    root = Path(tempfile.mkdtemp(prefix="restore-"))
    for path in paths:
        target = root / path
        if target.suffix:
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text("", encoding="utf-8")
        else:
            target.mkdir(parents=True, exist_ok=True)
    (root / "tools/toolchain").mkdir(parents=True, exist_ok=True)
    return root


class PlanTest(unittest.TestCase):
    def test_empty_tree_reports_every_step(self) -> None:
        root = tree()
        self.assertEqual([step.name for step in restore.missing(root)],
                         ["venv", "python313", "bpy"])

    def test_satisfied_steps_are_skipped(self) -> None:
        root = tree(restore.VENV_PYTHON, restore.PYTHON313, ".toolchain/bpy/bpy")
        # The fake interpreters cannot run `import zlib`, so verification is answered by a runner
        # that says "yes". What is tested here is the plan, not the interpreter.
        self.assertEqual(restore.missing(root, lambda *_: (0, "")), [])

    def test_the_bpy_step_asks_for_more_than_an_importable_name(self) -> None:
        # An empty directory called `bpy` imports as a namespace package, so a verify of
        # `import bpy` would report a half-unpacked wheel as ready.
        verify = next(step.verify for step in restore.STEPS if step.name == "bpy")
        assert verify is not None, "the bpy step has no verification command"
        self.assertIn("numpy", verify[-1])
        self.assertIn("bpy.app", verify[-1])

    def test_an_interpreter_that_exists_but_fails_verification_is_not_done(self) -> None:
        root = tree(restore.VENV_PYTHON, restore.PYTHON313)
        missing = restore.missing(root, lambda *_: (1, "No module named 'zlib'"))
        self.assertIn("python313", [step.name for step in missing])

    def test_a_complete_tree_has_nothing_left_to_do(self) -> None:
        root = tree(restore.VENV_PYTHON, restore.PYTHON313, ".toolchain/bpy/bpy")
        self.assertEqual(restore.missing(root, lambda *_: (0, "")), [])

    def test_dependencies_come_before_their_dependants(self) -> None:
        # bpy needs the 3.13 interpreter, which needs the venv that supplies its tooling.
        names = [step.name for step in restore.STEPS]
        self.assertLess(names.index("venv"), names.index("bpy"))
        self.assertLess(names.index("python313"), names.index("bpy"))


class CommandTest(unittest.TestCase):
    def test_venv_step_runs_the_bootstrap_script(self) -> None:
        root = tree()
        command = restore.command_for(restore.STEPS[0], root)
        self.assertEqual(command, ["tools/toolchain/bootstrap.sh"])

    def test_bpy_step_uses_the_python313_interpreter(self) -> None:
        root = tree()
        command = restore.command_for(restore.STEPS[2], root)
        self.assertEqual(command[0], restore.PYTHON313)
        self.assertTrue(command[1].endswith("stub_libs.py"))
        self.assertIn("--prepare", command)

    def test_system_step_uses_the_running_interpreter(self) -> None:
        command = restore.command_for(restore.STEPS[1], tree())
        self.assertEqual(command[0], sys.executable)
        self.assertTrue(command[1].endswith("build_python.py"))

    def test_a_script_that_exists_is_called_by_absolute_path(self) -> None:
        root = tree()
        (root / "tools/toolchain/bootstrap.sh").write_text("", encoding="utf-8")
        command = restore.command_for(restore.STEPS[0], root)
        self.assertEqual(command[0], str(root / "tools/toolchain/bootstrap.sh"))

    def test_every_step_states_why_it_is_needed(self) -> None:
        for step in restore.STEPS:
            self.assertGreater(len(step.note.split()), 3, step.name)


class DescribeTest(unittest.TestCase):
    def test_describe_names_the_probe_and_the_command(self) -> None:
        lines = restore.describe(tree())
        text = "\n".join(lines)
        self.assertIn(".toolchain/venv/bin/python is missing", text)
        self.assertIn("bootstrap.sh", text)
        self.assertIn("python313", text)

    def test_describe_is_empty_when_nothing_is_missing(self) -> None:
        root = tree(restore.VENV_PYTHON, restore.PYTHON313, ".toolchain/bpy/bpy")
        original = restore.satisfied
        def fake_satisfied(step: restore.Step, root: Path = restore.ROOT, runner: Any = None) -> bool:
            return (root / step.probe).exists()

        # A module-level function is replaced by another function with the same signature; the
        # parameters are named as `restore.satisfied` names them so callers may pass them by keyword.
        restore.satisfied = fake_satisfied
        try:
            self.assertEqual(restore.describe(root), [])
        finally:
            restore.satisfied = original


class EnvironmentTest(unittest.TestCase):
    def test_parse_reads_export_lines(self) -> None:
        parsed = restore.parse_environment(
            'export LD_LIBRARY_PATH=/a:/b\nexport PYTHONPATH="/x:/y"\n'
        )
        self.assertEqual(parsed, {"LD_LIBRARY_PATH": "/a:/b", "PYTHONPATH": "/x:/y"})

    def test_parse_ignores_anything_that_is_not_an_export(self) -> None:
        self.assertEqual(restore.parse_environment("no env here\n\n# comment\n"), {})

    def test_parse_keeps_colons_inside_values(self) -> None:
        parsed = restore.parse_environment("export PYTHONPATH='/one:/two:/three'\n")
        self.assertEqual(parsed["PYTHONPATH"], "/one:/two:/three")


class CheckTest(unittest.TestCase):
    def _root_with_interpreter(self) -> Path:
        return tree(restore.PYTHON313, restore.VENV_PYTHON)

    def test_failing_checks_names_the_broken_one(self) -> None:
        root = self._root_with_interpreter()

        def runner(command, environment, cwd):
            failing = "numpy" in " ".join(command)
            return (1, "ModuleNotFoundError: No module named 'numpy'") if failing else (0, "")

        problems = restore.failing_checks(root, runner)
        self.assertEqual(len(problems), 1)
        self.assertIn("bpy", problems[0])
        self.assertIn("numpy", problems[0])

    def test_failing_checks_is_quiet_when_everything_imports(self) -> None:
        root = self._root_with_interpreter()
        self.assertEqual(restore.failing_checks(root, lambda *_: (0, "")), [])

    def test_missing_interpreter_is_reported_before_any_check_runs(self) -> None:
        calls: list[list[str]] = []

        def runner(command, environment, cwd):
            calls.append(command)
            return (0, "")

        problems = restore.failing_checks(tree(), runner)
        self.assertEqual(len(problems), 1)
        self.assertIn(restore.PYTHON313, problems[0])
        self.assertEqual(calls, [], "nothing should be executed without an interpreter")

    def test_the_zlib_check_does_not_need_the_bpy_environment(self) -> None:
        by_name = {check.name: check for check in restore.CHECKS}
        self.assertIsNone(by_name["zlib"].environment)
        self.assertEqual(by_name["bpy"].environment, "bpy")


class GitStateTest(unittest.TestCase):
    """The reset that keeps the files is the one that wastes an afternoon."""

    def state(self, head: str, remote: str | None, branch: str = "arena/x") -> restore.GitState:
        return restore.GitState(branch=branch, head=head, remote=remote)

    def test_a_checkout_level_with_its_remote_is_silent(self) -> None:
        self.assertIsNone(restore.history_warning(self.state("abc1234", "abc1234")))

    def test_a_checkout_behind_its_remote_produces_a_warning_with_both_shas(self) -> None:
        warning = restore.history_warning(self.state("0715b010", "e1939287"))
        self.assertIsNotNone(warning)
        assert warning is not None
        self.assertIn("0715b010", warning)
        self.assertIn("e1939287", warning)
        self.assertIn("reset --hard", warning)

    def test_no_remote_branch_means_nothing_to_compare(self) -> None:
        self.assertIsNone(restore.history_warning(self.state("abc1234", None)))

    def test_not_a_repository_is_not_a_warning(self) -> None:
        self.assertIsNone(restore.history_warning(None))

    def test_git_state_parses_the_three_revisions(self) -> None:
        answers = {
            ("rev-parse", "--abbrev-ref", "HEAD"): (0, "main\n"),
            ("rev-parse", "HEAD"): (0, "1111111\n"),
            ("rev-parse", "--verify", "origin/main"): (0, "2222222\n"),
        }

        def run(arguments, root):
            return answers.get(tuple(arguments), (1, ""))

        state = restore.git_state(tree(), run)
        self.assertIsNotNone(state)
        assert state is not None  # narrows for the type checker, `assertIsNotNone` does not
        self.assertEqual(state.branch, "main")
        self.assertEqual(state.head, "1111111")
        self.assertEqual(state.remote, "2222222")
        self.assertTrue(state.behind)

    def test_a_detached_head_is_reported_as_unknown(self) -> None:
        def run(arguments, root):
            return (0, "HEAD\n") if arguments[:2] == ["rev-parse", "--abbrev-ref"] else (0, "abc\n")

        self.assertIsNone(restore.git_state(tree(), run))

    def test_a_missing_remote_ref_is_tolerated(self) -> None:
        def run(arguments, root):
            if arguments[:2] == ["rev-parse", "--abbrev-ref"]:
                return (0, "main\n")
            if arguments == ["rev-parse", "HEAD"]:
                return (0, "1111111\n")
            return (128, "")

        state = restore.git_state(tree(), run)
        self.assertIsNotNone(state)
        assert state is not None
        self.assertIsNone(state.remote)


class CommandLineTest(unittest.TestCase):
    def _run(self, arguments: list[str]) -> tuple[int, str]:
        buffer = io.StringIO()
        with redirect_stdout(buffer):
            code = restore.main(arguments)
        return code, buffer.getvalue()

    def test_check_mode_fails_when_a_step_is_missing(self) -> None:
        code, output = self._run(["--check", "--root", str(tree())])
        self.assertEqual(code, 1)
        self.assertIn("3 step(s) missing", output)

    def test_check_mode_passes_on_a_complete_tree(self) -> None:
        root = tree(restore.VENV_PYTHON, restore.PYTHON313, ".toolchain/bpy/bpy")
        # The checks run the interpreter, so the stub has to be runnable, not just present.
        interpreter = root / restore.PYTHON313
        interpreter.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
        interpreter.chmod(0o755)
        code, output = self._run(["--check", "--root", str(root)])
        self.assertEqual(code, 0)
        self.assertIn("environment complete", output)

    def test_dry_run_builds_nothing(self) -> None:
        root = tree()
        code, output = self._run(["--dry-run", "--root", str(root)])
        self.assertEqual(code, 0)
        self.assertIn("bootstrap.sh", output)
        self.assertFalse((root / restore.VENV_PYTHON).exists())


if __name__ == "__main__":
    unittest.main()
