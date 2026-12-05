#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Report what this machine can actually do, before a build fails and says so badly.

Every environment this project runs in forgets something. The sandbox loses ``/tmp``; a CI
image has no ImageMagick; a developer laptop has no CMake; the same script works on one and
dies on another with "command not found" twenty minutes into a build. This tool answers the
question once, in one table, and separates *what a gate needs* from *what a release needs*.

Exit codes: 0 always, unless ``--require`` names a capability that is missing.
"""

from __future__ import annotations

import argparse
import glob
import json
import os
import shutil
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
VENV = ROOT / ".toolchain" / "venv"


@dataclass(frozen=True)
class Tool:
    name: str
    binaries: tuple[str, ...]
    purpose: str
    needed_for: str
    version_args: tuple[str, ...] = ("--version",)


# Places a browser actually lives on these runners: a distro package, a Playwright download,
# a puppeteer cache. "chromium is missing" is only true if none of them exists.
CHROMIUM_GLOBS: tuple[str, ...] = (
    "~/.cache/ms-playwright/chromium-*/chrome-linux/chrome",
    "~/.cache/puppeteer/chrome/*/chrome-linux64/chrome",
    "~/.cache/puppeteer/chrome/*/chrome-linux/chrome",
    "/opt/google/chrome/chrome",
    "/usr/lib/chromium/chromium",
)

TOOLS: tuple[Tool, ...] = (
    Tool("python", ("python3",), "all tooling", "gates"),
    Tool("git", ("git",), "version control, upsteam pins", "gates"),
    Tool("imagemagick", ("convert", "magick"), "rasterising logo, wordmark, MSIX tiles", "gates"),
    Tool("node", ("node",), "docs build, Playwright screenshots", "docs"),
    Tool("npm", ("npm",), "browser tooling", "docs"),
    Tool("chromium", ("chromium", "chromium-browser", "google-chrome"), "headless PDF/screenshots of docs", "docs"),
    Tool("gcc", ("gcc",), "C++ toolchain", "build"),
    Tool("g++", ("g++",), "C++ toolchain", "build"),
    Tool("cmake", ("cmake",), "configuring the native build", "build"),
    Tool("ninja", ("ninja",), "building the native tree", "build"),
    Tool("zig", ("zig",), "cross-compiling for Windows/macOS", "build", version_args=("version",)),
    Tool("make", ("make",), "legacy makefiles in sculper/tests", "gates"),
    Tool("clang", ("clang",), "second compiler for warnings parity", "build"),
    Tool("gh", ("gh",), "pull requests, releases", "release"),
    Tool("signtool", ("signtool", "osslsigncode"), "signing", "release"),
    Tool("wine", ("wine",), "running Windows artefacts on Linux CI", "release"),
    Tool("xvfb", ("xvfb-run",), "headless UI tests", "ui"),
)


def version_of(binary: str, args: tuple[str, ...]) -> str:
    try:
        out = subprocess.run(
            [binary, *args], capture_output=True, text=True, timeout=10,
            check=False,
        )
    except (OSError, subprocess.TimeoutExpired):
        return "?"
    text = (out.stdout or out.stderr).strip().splitlines()
    return text[0].strip() if text else "?"


def find(tool: Tool) -> tuple[str | None, str]:
    """Prefer the repository venv, then PATH: the venv is the only thing that survives."""
    venv_bin = VENV / "bin" / tool.name
    if venv_bin.is_file() and os.access(venv_bin, os.X_OK):
        return str(venv_bin), ""
    if tool.name == "zig":
        # ziglang is a Python package: the compiler lives inside site-packages, not in bin/.
        for candidate in sorted(VENV.glob("lib/python*/site-packages/ziglang/zig")):
            if candidate.is_file():
                return str(candidate), ""
    # A separate name: `candidate` above is a `Path` from the zig lookup, and reusing it for a
    # `str` from PATH is the kind of quiet confusion mypy exists to point out.
    for name in tool.binaries:
        found = shutil.which(name)
        if found:
            return found, ""
    if tool.name == "chromium":
        for pattern in CHROMIUM_GLOBS:
            for match in sorted(glob.glob(os.path.expanduser(pattern))):
                return match, ""
    return None, "not found"


REQUIREMENTS = Path(__file__).resolve().parent / "requirements.txt"


def requirement_names() -> tuple[str, ...]:
    """Read the pins instead of keeping a second list of them.

    A hardcoded tuple here silently stops reporting any package added to requirements.txt - the
    doctor keeps saying "all good" for a dependency nobody checks.
    """
    try:
        text = REQUIREMENTS.read_text(encoding="utf-8")
    except OSError:
        return ()
    names = []
    for raw_line in text.splitlines():
        line = raw_line.split("#", 1)[0].strip()
        if "==" in line:
            names.append(line.split("==", 1)[0].strip().replace("_", "-").lower())
    return tuple(names)


def python_packages() -> dict[str, str]:
    """Ask the venv, not the interpreter running us: that is where the pins live."""
    wanted = requirement_names()
    probe = (
        "import importlib.metadata as md, json, sys\n"
        f"names = {wanted!r}\n"
        "out = {}\n"
        "for name in names:\n"
        "    try:\n"
        "        out[name] = md.version(name)\n"
        "    except md.PackageNotFoundError:\n"
        "        out[name] = None\n"
        "print(json.dumps(out))\n"
    )
    interpreter = VENV / "bin" / "python"
    command = [str(interpreter)] if interpreter.is_file() else [sys.executable]
    try:
        result = subprocess.run(
            [*command, "-c", probe], capture_output=True, text=True, timeout=20,
            check=False,
        )
        raw = json.loads(result.stdout)
    except (OSError, subprocess.TimeoutExpired, json.JSONDecodeError):
        raw = {}
    return {name: (raw.get(name) or "—") for name in wanted}


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--require",
        action="append",
        default=[],
        help="exit 1 if a capability (tool name or 'gates'/'build'/'docs'/'release') is missing",
    )
    parser.add_argument("--json", action="store_true", help="machine-readable output")
    args = parser.parse_args(argv)

    rows: list[dict[str, object]] = []
    for tool in TOOLS:
        path, _ = find(tool)
        rows.append(
            {
                "name": tool.name,
                "found": bool(path),
                "path": path or "",
                "version": version_of(path, tool.version_args) if path else "",
                "purpose": tool.purpose,
                "needed_for": tool.needed_for,
            }
        )

    venv_python = VENV / "bin" / "python"
    # The report is a JSON object with mixed values by nature; a `dict[str, object]` keeps the shape
    # honest and the three reads below narrow with isinstance instead of trusting the dict.
    status: dict[str, object] = {
        "python": sys.version.split()[0],
        "venv": str(VENV.relative_to(ROOT)) if venv_python.is_file() else None,
        "packages": python_packages(),
        "tools": rows,
    }

    if args.json:
        print(json.dumps(status, indent=2))
    else:
        print(f"python {status['python']}  venv {status['venv'] or 'missing (run tools/toolchain/bootstrap.sh)'}")
        print()
        width = max(len(str(row["name"])) for row in rows)
        for row in rows:
            mark = "ok  " if row["found"] else "--  "
            version = str(row["version"] if row["found"] else row["purpose"])
            print(f"  {mark}{row['name']:<{width}}  {version[:60]}")
        print()
        packages = status["packages"]
        if isinstance(packages, dict):
            print("  pinned python packages (venv): "
                  + ", ".join(f"{name} {version}" for name, version in packages.items()))

    missing = {str(row["name"]) for row in rows if not row["found"]}
    failures = []
    for requirement in args.require:
        if requirement in missing:
            failures.append(requirement)
    # Capability groups: a group is satisfied when every tool in it is present.
    groups = {tool.needed_for for tool in TOOLS}
    for requirement in args.require:
        if requirement in groups:
            lacking = [t.name for t in TOOLS if t.needed_for == requirement and t.name in missing]
            if lacking:
                failures.append(f"{requirement} ({', '.join(lacking)})")

    if failures:
        print(f"\nerror: missing capabilities: {'; '.join(failures)}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
