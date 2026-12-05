#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run mypy over the tools tree and hold it to a ratchet.

mypy found 328 errors in 33 files when it was first pointed at `tools/`. Making all of that green
in one commit would have been unreviewable, so the work was split and the gate was written to
survive the split:

* **Production modules** (`tools/**` without `test_*.py`) must be completely clean. That is a hard
  requirement, not a budget -- the 27 errors that lived there are fixed and may not come back.
* **Test modules** may carry a *count* of errors, frozen in `mypy_baseline.json`. Tests may go
  down freely, they may not go up, and a new test file starts at zero.

As of the commit that added this gate both tiers are at zero: 328 errors, then 0, with the test
files fixed by declaring the attributes `setUpClass` assigns as `ClassVar` and by narrowing the
optional values the assertions already checked. The allowance stays because the next deliberate
debt -- a third-party stub that lies, a module that cannot be typed yet -- needs somewhere to be
frozen instead of a `# type: ignore` that nobody revisits.

`--write` re-freezes the baseline after an improvement, `--check` (what CI runs) only reports.
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BASELINE = Path(__file__).with_name("mypy_baseline.json")
TARGET = "tools"
MYPY_ARGS = ("--ignore-missing-imports", "--no-error-summary", "--show-error-codes")

# `tools/docs/check_counts.py:12: error: Name "x" already defined  [no-redef]`
FINDING_RE = re.compile(
    r"^(?P<path>[^\s:][^:]*):(?P<line>\d+):(?:(?P<column>\d+):)? error: "
    r"(?P<message>.*?)(?:\s+\[(?P<code>[a-z][a-z0-9-]*)\])?$"
)
SUMMARY_RE = re.compile(r"^Found \d+ errors? in \d+ files? \(checked \d+ source files?\)$")


@dataclass(frozen=True)
class Finding:
    """One mypy error line."""

    path: str
    line: int
    code: str
    message: str

    def as_dict(self) -> dict[str, object]:
        return {"path": self.path, "line": self.line, "code": self.code, "message": self.message}


def is_test_module(path: str) -> bool:
    """True for the files that are allowed to carry a frozen error count."""
    name = Path(path).name
    return name.startswith("test_") or name.endswith("_test.py")


def parse(output: str) -> list[Finding]:
    """Extract findings from mypy's plain-text output.

    Summary lines, "Success: no issues found" and continuation lines of multi-line messages are
    skipped -- only the head line of an error carries path, line and code.
    """
    findings: list[Finding] = []
    for raw in output.splitlines():
        line = raw.rstrip()
        if not line or SUMMARY_RE.match(line):
            continue
        match = FINDING_RE.match(line)
        if match is None:
            continue
        findings.append(
            Finding(
                path=Path(match.group("path")).as_posix(),
                line=int(match.group("line")),
                code=match.group("code") or "",
                message=match.group("message"),
            )
        )
    return findings


def summarize(findings: list[Finding]) -> dict[str, int]:
    """Count findings per file, sorted so the JSON baseline has a stable shape."""
    counts: dict[str, int] = {}
    for finding in findings:
        counts[finding.path] = counts.get(finding.path, 0) + 1
    return {path: counts[path] for path in sorted(counts)}


def load_baseline(path: Path = BASELINE) -> dict[str, object]:
    data = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(data, dict):
        raise ValueError(f"{path}: baseline must be a JSON object")
    return data


def baseline_files(data: dict[str, object]) -> dict[str, int]:
    files = data.get("files", {})
    if not isinstance(files, dict):
        raise ValueError("baseline: 'files' must be an object")
    return {str(name): int(count) for name, count in files.items()}


def compare(counts: dict[str, int], baseline: dict[str, int]) -> list[str]:
    """Return the regressions: a new error, more errors than frozen, or an error in production.

    A file that improved is *not* a regression; `slack` reports those so an improvement can be
    frozen with `--write` instead of silently widening the budget.
    """
    problems: list[str] = []
    for path, count in counts.items():
        if not is_test_module(path):
            problems.append(f"{path}: {count} error(s) in a production module, which must stay at 0")
            continue
        allowed = baseline.get(path, 0)
        if count > allowed:
            problems.append(f"{path}: {count} error(s), baseline allows {allowed}")
    return problems


def slack(counts: dict[str, int], baseline: dict[str, int]) -> list[str]:
    """Files that are better than the baseline (or gone), i.e. `--write` would tighten them."""
    notes: list[str] = []
    for path, allowed in baseline.items():
        count = counts.get(path, 0)
        if count < allowed:
            if count == 0:
                notes.append(f"{path}: now clean (baseline {allowed}), drop it")
            else:
                notes.append(f"{path}: {count} error(s), baseline {allowed}, tighten it")
    return notes


def render_baseline(counts: dict[str, int], total: int) -> str:
    data = {
        "comment": (
            "Frozen mypy error counts for test modules only. Production modules must be clean and "
            "are not listed. Rewrite with `python3 tools/quality/mypy_gate.py --write`."
        ),
        "total": total,
        "files": {path: count for path, count in counts.items() if is_test_module(path)},
    }
    return json.dumps(data, indent=0, ensure_ascii=False) + "\n"


def run_mypy(args: list[str] | None = None) -> tuple[int, str]:
    """Run mypy in this interpreter; returns (returncode, combined output)."""
    command = [sys.executable, "-m", "mypy", *(args or (TARGET, *MYPY_ARGS))]
    try:
        completed = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, check=False)
    except FileNotFoundError:  # pragma: no cover - mypy is installed in the toolchain
        return 2, "mypy is not importable in this interpreter"
    return completed.returncode, completed.stdout + completed.stderr


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--write", action="store_true", help="re-freeze the baseline")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--check", action="store_true", help="fail on regressions only (default)")
    group.add_argument("--tight", action="store_true", help="also fail when the baseline is loose")
    parser.add_argument("--summary", action="store_true", help="print the per-file table")
    parser.add_argument("--from-file", type=Path, help="read mypy output from a file instead of running it")
    options = parser.parse_args(argv)

    if options.from_file is not None:
        code, output = 0, options.from_file.read_text(encoding="utf-8")
    else:
        code, output = run_mypy()
        if code not in (0, 1):
            print(output.strip() or f"mypy exited with {code}", file=sys.stderr)
            return 1

    findings = parse(output)
    counts = summarize(findings)
    production = {path: count for path, count in counts.items() if not is_test_module(path)}
    tests = {path: count for path, count in counts.items() if is_test_module(path)}

    if options.write:
        BASELINE.write_text(render_baseline(counts, len(findings)), encoding="utf-8")
        print(f"wrote {BASELINE.name}: {len(findings)} error(s) in {len(counts)} file(s)")
        # A production error is never frozen: the baseline only holds test debt, so writing one
        # must not turn a red tree green.
        for path, count in production.items():
            print(f"error: {path}: {count} error(s) in a production module, which must stay at 0",
                  file=sys.stderr)
        return 1 if production else 0

    if options.summary:
        for path, count in sorted(counts.items(), key=lambda item: (-item[1], item[0])):
            kind = "test" if is_test_module(path) else "prod"
            print(f"{count:4d}  {kind}  {path}")
        print(f"{len(findings):4d}  total ({len(counts)} files)")

    baseline = baseline_files(load_baseline(BASELINE))
    problems = compare(counts, baseline)
    notes = slack(counts, baseline)

    print(
        f"mypy: {len(findings)} error(s) in {len(counts)} file(s) -- "
        f"production {sum(production.values())} in {len(production)} file(s), "
        f"tests {sum(tests.values())} in {len(tests)} file(s), "
        f"baseline {sum(baseline.values())}"
    )
    if notes:
        for note in notes:
            print(f"note: {note} (run --write to tighten)")
    for problem in problems:
        print(f"error: {problem}", file=sys.stderr)
    if options.tight and notes:
        print("error: baseline is loose, run --write", file=sys.stderr)
        return 1
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
