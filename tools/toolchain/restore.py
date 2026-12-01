#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Rebuild the throwaway half of this repository.

Two things disappear even though the recipes survive: `.toolchain/` (the venv, the CPython build
that matches the bpy wheel, the wheel itself) and anything that yanked the checkout back to its
base commit. Both are recoverable, and both cost twenty minutes of rediscovery if nobody wrote
down the order. This file is that order.

What it does *not* do: recover a reset checkout. If `git log` shows the base commit and every
file is untracked, the history is still on the remote - `git fetch` and `git reset --hard` are
one command, but they throw away uncommitted work, so they stay manual on purpose.

Usage:
    python3 tools/toolchain/restore.py            # build whatever is missing, then verify
    python3 tools/toolchain/restore.py --check    # report only; exit 1 if something is missing
    python3 tools/toolchain/restore.py --dry-run  # print the commands instead of running them
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

VENV_PYTHON = ".toolchain/venv/bin/python"
PYTHON313 = ".toolchain/python313/bin/python3.13"


@dataclass(frozen=True)
class Step:
    """One recoverable piece of the environment, and what proves it is there."""

    name: str
    probe: str
    command: tuple[str, ...]
    note: str
    verify: tuple[str, ...] | None = None
    environment: str | None = None


@dataclass(frozen=True)
class Check:
    """Something that can exist and still be broken, so it has to be run, not looked at."""

    name: str
    interpreter: str
    arguments: tuple[str, ...]
    environment: str | None
    note: str


# Order matters: each step builds on the one before it.
STEPS = (
    Step(
        "venv",
        VENV_PYTHON,
        ("tools/toolchain/bootstrap.sh",),
        "pinned Python packages for the tools (fontTools, cmake, ninja, zig, PyYAML)",
    ),
    Step(
        "python313",
        PYTHON313,
        ("{system_python}", "tools/compat/headless/build_python.py"),
        "CPython 3.13 for the bpy wheel, with the zlib extension the image does not have",
        # A directory that exists is not an interpreter that works: the interrupted build in this
        # session left a python3.13 that fails on `import zlib`, and the next step then died
        # unpacking a wheel instead of saying why.
        verify=("{python313}", "-c", "import zlib, zipfile"),
    ),
    Step(
        "bpy",
        ".toolchain/bpy/bpy",
        ("{python313}", "tools/compat/headless/stub_libs.py", "--prepare"),
        "bpy 5.2.5 wheel, stub libraries and its own dependencies",
        # Unpacking a wheel is not the same as importing it, and `import bpy` alone is not enough:
        # an *empty* directory named `bpy` imports as a namespace package and reports success
        # while nothing is there. Touching `bpy.app` and numpy (installed from the wheel's
        # metadata, and skipped when a wheel is unpacked by hand) is what proves it works.
        verify=("{python313}", "-c", "import bpy, numpy; print(bpy.app.version_string)"),
        environment="bpy",
    ),
)

CHECKS = (
    Check(
        "zlib",
        "{python313}",
        ("-c", "import zlib, gzip, zipfile"),
        None,
        "an interpreter without zlib cannot read a .zip, which is how extensions install",
    ),
    Check(
        "bpy",
        "{python313}",
        ("-c", "import bpy, numpy"),
        "bpy",
        "the wheel imports and finds numpy - the failure mode when its metadata is skipped",
    ),
)

INTERPRETERS = {"{venv}": VENV_PYTHON, "{python313}": PYTHON313}


def resolve(token: str) -> str:
    """Turn a placeholder into a path, leaving real commands alone."""
    if token == "{system_python}":
        return sys.executable or "python3"
    return INTERPRETERS.get(token, token)


def command_for(step: Step, root: Path = ROOT) -> list[str]:
    resolved = [resolve(token) for token in step.command]
    head = resolved[0]
    if not head.startswith("/") and (root / head).exists():
        resolved[0] = str(root / head)
    return resolved


def satisfied(step: Step, root: Path = ROOT, runner=None) -> bool:
    """A step is done when its probe exists and its `verify` command accepts the result."""
    if not (root / step.probe).exists():
        return False
    if step.verify is None:
        return True
    command = [resolve(token) for token in step.verify]
    command[0] = str(root / command[0]) if not command[0].startswith("/") else command[0]
    runner = runner or _run
    environment = bpy_environment(root) if step.environment == "bpy" else {}
    code, _ = runner(command, environment, root)
    return code == 0


def missing(root: Path = ROOT, runner=None) -> list[Step]:
    """The steps that are not done yet, in the order they have to run."""
    return [step for step in STEPS if not satisfied(step, root, runner)]


def parse_environment(text: str) -> dict[str, str]:
    """Read `export KEY=VALUE` lines, which is what stub_libs.py --print-env emits."""
    environment: dict[str, str] = {}
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line.startswith("export "):
            continue
        key, _, value = line[len("export "):].partition("=")
        environment[key.strip()] = value.strip().strip('"').strip("'")
    return environment


def bpy_environment(root: Path = ROOT) -> dict[str, str]:
    """The LD_LIBRARY_PATH/PYTHONPATH pair `import bpy` needs, from the recipe that defines it."""
    script = root / "tools/compat/headless/stub_libs.py"
    completed = subprocess.run(
        [sys.executable, str(script), "--print-env"], capture_output=True, text=True,
        check=False,
    )
    return parse_environment(completed.stdout)


def failing_checks(root: Path = ROOT, runner=None) -> list[str]:
    """Run the checks whose interpreter exists and name the ones that fail."""
    runner = runner or _run
    if not (root / PYTHON313).exists():
        return ["{python313} is missing - the checks cannot run (build it first)".replace(
            "{python313}", PYTHON313)]
    environment = bpy_environment(root)
    problems: list[str] = []
    for check in CHECKS:
        extra = environment if check.environment == "bpy" else {}
        code, output = runner(
            [str(root / PYTHON313), *check.arguments], extra, root
        )
        if code != 0:
            problems.append(f"{check.name}: {check.note} ({_last_line(output)})")
    return problems


def _run(command: list[str], environment: dict[str, str], root: Path) -> tuple[int, str]:
    import os

    merged = {**os.environ, **environment}
    try:
        completed = subprocess.run(
            command, capture_output=True, text=True, cwd=str(root), env=merged,
            check=False,
        )
    except OSError as error:  # not executable, or gone between the probe and the call
        return 127, str(error)
    return completed.returncode, completed.stderr or completed.stdout


def _last_line(text: str) -> str:
    lines = [line for line in text.strip().splitlines() if line.strip()]
    return lines[-1].strip() if lines else "no output"


@dataclass(frozen=True)
class GitState:
    """Where the checkout stands relative to its remote branch."""

    branch: str
    head: str
    remote: str | None

    @property
    def behind(self) -> bool:
        return self.remote is not None and self.head != self.remote


def git_state(root: Path = ROOT, run=None) -> GitState | None:
    """The checkout's HEAD and the remote branch it should match, or None outside a repository.

    This exists because the environment has twice restored a checkout to its base commit while
    keeping the files, which looks like a normal working tree until a script that lives in a
    directory the snapshot skips (`tools/build/`) turns out to be missing.
    """
    run = run or _git

    def read(*arguments: str) -> str | None:
        code, output = run(list(arguments), root)
        return output.strip() if code == 0 and output.strip() else None

    branch = read("rev-parse", "--abbrev-ref", "HEAD")
    head = read("rev-parse", "HEAD")
    if branch is None or head is None or branch == "HEAD":
        return None
    remote = read("rev-parse", "--verify", f"origin/{branch}")
    return GitState(branch=branch, head=head, remote=remote)


def _git(arguments: list[str], root: Path) -> tuple[int, str]:
    try:
        completed = subprocess.run(
            ["git", *arguments], capture_output=True, text=True, cwd=str(root),
            check=False,
        )
    except OSError as error:
        return 127, str(error)
    return completed.returncode, completed.stdout


def history_warning(state: GitState | None) -> str | None:
    """One line when the checkout is behind its remote branch, otherwise None."""
    if state is None:
        return None
    if not state.behind:
        return None
    head = (state.head or "?")[:8]
    remote = (state.remote or "?")[:8]
    return (
        f"HEAD {head} is not origin/{state.branch} {remote} - the checkout "
        "was reset. Fetch, back up uncommitted work, then `git reset --hard` "
        "(see tools/toolchain/README.md, 'Nach einem Reset')"
    )


def describe(root: Path = ROOT) -> list[str]:
    """Human-readable version of `missing()`, one line per step."""
    lines: list[str] = []
    for step in missing(root):
        state = "is missing or does not work" if (root / step.probe).exists() else "is missing"
        lines.append(f"{step.name:10s} {step.probe} {state} - {step.note}")
        lines.append(f"           {' '.join(command_for(step, root))}")
    return lines


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="report only")
    parser.add_argument("--dry-run", action="store_true", help="print commands, run nothing")
    parser.add_argument("--root", type=Path, default=ROOT, help="repository root")
    arguments = parser.parse_args(argv)
    root = arguments.root.resolve()

    pending = missing(root)
    warning = history_warning(git_state(root))
    if arguments.check:
        lines = describe(root)
        for line in lines:
            print(line)
        if warning:
            print(f"git      {warning}")
        problems = failing_checks(root) if not pending else []
        for problem in problems:
            print(f"check  {problem}")
        if pending or problems or warning:
            print(
                f"\n{len(pending)} step(s) missing, {len(problems)} check(s) failing, "
                f"{1 if warning else 0} git warning(s)"
            )
            return 1
        print(f"environment complete ({len(CHECKS)} checks passed)")
        return 0

    if not pending:
        print("environment complete - nothing to build")
    for step in pending:
        command = command_for(step, root)
        print(f"== {step.name}: {' '.join(command)}")
        if arguments.dry_run:
            continue
        try:
            completed = subprocess.run(command, cwd=str(root), check=False)
        except OSError as error:
            print(f"error: {step.name} could not start: {error}", file=sys.stderr)
            return 127
        if completed.returncode != 0:
            print(f"error: {step.name} failed with {completed.returncode}", file=sys.stderr)
            return completed.returncode

    if arguments.dry_run:
        return 0
    problems = failing_checks(root)
    for problem in problems:
        print(f"check  {problem}")
    if problems:
        return 1
    print("environment ready")
    return 0


if __name__ == "__main__":
    sys.exit(main())
