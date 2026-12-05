#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Finding a Blender and an environment that can import it.

Two test suites need this - the add-on corpus and the exporter goldens - and both were about
to grow their own copy, which is how two gates end up measuring different Blenders. The
rules are short enough to state:

  * the interpreter is whatever `SCULPER_BLENDER_PYTHON` says, else `.toolchain/python313`
    when it exists, else the interpreter running the script. That last case is CI, where
    `bpy` comes from PyPI and `.toolchain` does not exist.
  * the environment comes from the toolchain's own `--print-env`, not from a hard-coded
    list of paths: in this container the wheel needs stub libraries on `LD_LIBRARY_PATH`,
    on a machine with X11/GL it does not, and a copy of the paths breaks in exactly one of
    those two places.
"""

from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
TOOLCHAIN_PYTHON = REPO_ROOT / ".toolchain" / "python313" / "bin" / "python3.13"
ENV_SCRIPT = REPO_ROOT / "tools" / "compat" / "headless" / "stub_libs.py"


def choose_python(override: str | None, toolchain: Path = TOOLCHAIN_PYTHON,
                  fallback: str | None = None) -> str:
    """Which interpreter has `bpy`: the one named, else the repository's, else this one."""
    if override:
        return override
    return str(toolchain) if Path(toolchain).exists() else (fallback or sys.executable)


def parse_print_env(text: str) -> dict[str, str]:
    """`export K=V` lines, as emitted by stub_libs.py --print-env."""
    environment: dict[str, str] = {}
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line.startswith("export "):
            continue
        key, _, value = line[len("export "):].partition("=")
        if key:
            environment[key.strip()] = value.strip()
    return environment


def blender_environment(base: dict[str, str] | None = None) -> dict[str, str]:
    """Environment in which `import bpy` works, asked from the toolchain."""
    environment = dict(os.environ if base is None else base)
    try:
        text = subprocess.run([sys.executable, str(ENV_SCRIPT), "--print-env"],
                              capture_output=True, text=True, timeout=120, check=False).stdout
    except Exception:
        text = ""
    for key, value in parse_print_env(text).items():
        previous = environment.get(key, "")
        environment[key] = f"{value}{os.pathsep}{previous}" if previous else value
    return environment
