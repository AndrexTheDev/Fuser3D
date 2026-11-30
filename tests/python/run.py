#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the pinned subset of Blender's own Python tests and compare with the manifest.

    python3 tests/python/fetch.py                 # once: pinned blobs into .cache
    .toolchain/python313/bin/python3.13 tests/python/run.py
    tests/python/run.py --only bl_pyapi_text.py --verbose

Exit 0 means every measured file behaved as declared - *including* the ones declared to fail.
That is the point: `expect` in the manifest is a claim about a pinned blob on a pinned Blender,
and this runner is the only thing allowed to disagree with it.

What is measured per file:

  passes          exit 0 and nothing in the output claims a problem
  reports         exit 0, but the file itself printed problem markers (`Error (total): N`)
  fails           non-zero exit, for a reason the manifest states
  environment     not the file's fault: this interpreter lacks a module it needs
  harness         the runner inside Blender could not even start the file

`needs-harness` entries are never run: they parse `--testdir`, `--src-testdir` or `--oiiotool`
and are driven by Blender's CMake runner against a full source tree.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
sys.path.insert(0, str(Path(__file__).resolve().parent))

import upstream  # noqa: E402
from bpy_env import blender_environment, choose_python  # noqa: E402

HERE = Path(__file__).resolve().parent
CHILD = HERE / "run_test.py"
MARKER = "SCULPER_UPSTREAM_RESULT "

#: Modules a complete CPython has and this repository's build does not. Same list as the add-on
#: corpus uses: the finding belongs to the toolchain, not to the test file.
ENVIRONMENT_GAPS = ("_ctypes", "_ssl", "_sqlite3", "_bz2", "_lzma", "_hashlib", "_uuid")

TOTAL_RE = re.compile(r"Error \(total\):\s*(\d+)")


def environment_gap(text: str) -> str:
    missing = re.findall(r"No module named '([^']+)'", text)
    for name in missing:
        if name in ENVIRONMENT_GAPS:
            return f"this Python is built without {name}"
    return ""


def measure(python: str, manifest: upstream.Manifest, entry: upstream.Entry,
            environment: dict[str, str], timeout: float) -> dict:
    script = upstream.local_path(manifest, entry)
    result = {"path": entry.path, "expected": entry.expect}
    try:
        completed = subprocess.run([python, str(CHILD), str(script)],
                                   capture_output=True, text=True, env=environment,
                                   cwd=str(script.parent), timeout=timeout)
    except subprocess.TimeoutExpired:
        result.update(measured="harness", exit=None, seconds=timeout,
                      detail=f"no result after {timeout:.0f}s")
        return result

    output = completed.stdout + completed.stderr
    payload = None
    for line in completed.stdout.splitlines():
        if line.startswith(MARKER):
            payload = json.loads(line[len(MARKER):])
    if payload is None:
        result.update(measured="harness", exit=completed.returncode,
                      detail=(output.strip().splitlines() or ["no output"])[-1][:300])
        return result

    error = payload.get("error") or {}
    total = TOTAL_RE.search(output)
    message_lines = (error.get("message") or "").splitlines()
    result.update(exit=completed.returncode, error=error.get("type", ""),
                  error_message=message_lines[0][:300] if message_lines else "",
                  total=int(total.group(1)) if total else 0,
                  marker=total.group(0) if total else "",
                  failed_lines=output.count("\nFAILED ("),
                  output="\n".join(output.splitlines()[-40:]))
    gap = environment_gap(output)
    if gap:
        result["measured"] = "environment"
        result["detail"] = gap
    elif "harness" in error.get("type", "").lower():
        result["measured"] = "harness"
        result["detail"] = error.get("message", "")
    elif completed.returncode == 0 and (result["total"] or result["failed_lines"]):
        result["measured"] = "reports"
        result["detail"] = (f"{result['marker']}" if result["marker"]
                            else f"{result['failed_lines']} failing test(s)")
    elif completed.returncode == 0:
        result["measured"] = "passes"
    else:
        result["measured"] = "fails"
        result["detail"] = f"{result['error']}: {result['error_message']}"
    return result


def verdict(entry: upstream.Entry, result: dict) -> tuple[bool, str]:
    """Does the measurement match the declaration, and if not, what is the difference?"""
    measured = result.get("measured")
    if entry.expect == "needs-harness":
        return True, "not run (needs the CMake harness)"
    if measured == "environment":
        # Not a pass, not a failure: a skip with a reason, and the CI runner measures it.
        return True, f"skipped: {result.get('detail', '')}"
    if measured == entry.expect:
        if entry.expect == "reports" and entry.observed:
            # The exact marker text is the claim: "Error (total): 285" is a baseline, and 286
            # means something in the build changed the defaults the file checks.
            if entry.observed != str(result.get("detail", "")).strip():
                return False, f"reported '{result.get('detail')}', declared '{entry.observed}'"
        return True, str(result.get("detail", ""))
    return False, (f"measured {measured}"
                   + (f" ({result['detail']})" if result.get("detail") else "")
                   + f", declared {entry.expect}")


def build_report(manifest: upstream.Manifest, results: list[dict]) -> dict:
    classes: dict[str, int] = {}
    for result in results:
        classes[result["measured"]] = classes.get(result["measured"], 0) + 1
    return {
        "upstream": manifest.upstream,
        "measured": len(results),
        "failed": [result["path"] for result in results if not result["ok"]],
        "classes": classes,
        "tests": results,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--manifest", type=Path, default=upstream.MANIFEST)
    parser.add_argument("--python", default=choose_python(os.environ.get("SCULPER_BLENDER_PYTHON")))
    parser.add_argument("--only", action="append", default=[], metavar="PATH")
    parser.add_argument("--timeout", type=float, default=600.0, metavar="SECONDS")
    parser.add_argument("--report", type=Path)
    parser.add_argument("--verbose", action="store_true", help="print the output of failures")
    args = parser.parse_args(argv)

    try:
        manifest = upstream.load(args.manifest)
    except (OSError, KeyError, ValueError, upstream.ManifestError) as exception:
        print(f"manifest: {exception}", file=sys.stderr)
        return 2

    problems = upstream.validate(manifest)
    if problems:
        for problem in problems:
            print(f"manifest: {problem}", file=sys.stderr)
        return 1

    absent = upstream.missing(manifest)
    if absent:
        print(f"{len(absent)} pinned file(s) not cached - run tests/python/fetch.py first "
              f"(e.g. {absent[0].path})", file=sys.stderr)
        return 1

    if not (Path(args.python).exists() or __import__("shutil").which(args.python)):
        print(f"tests/python: {args.python} does not exist", file=sys.stderr)
        return 1

    environment = blender_environment()
    entries = [entry for entry in manifest.tests
               if not args.only or entry.path in args.only]

    results: list[dict] = []
    for entry in entries:
        if entry.expect == "needs-harness":
            ok, detail = verdict(entry, {"measured": "needs-harness"})
            results.append({"path": entry.path, "expected": entry.expect,
                            "measured": "needs-harness", "ok": ok, "detail": entry.reason})
            print(f"decl   {entry.path:<34} {entry.expect:<14} {entry.reason[:60]}")
            continue
        result = measure(args.python, manifest, entry, environment, args.timeout)
        ok, detail = verdict(entry, result)
        result["ok"] = ok
        result["detail"] = detail
        results.append(result)
        mark = "ok  " if ok else "FAIL"
        print(f"{mark}   {entry.path:<34} {result['measured']:<14} "
              f"({entry.expect}) {detail[:70]}")
        if not ok and args.verbose:
            for line in (result.get("output") or "").splitlines()[-15:]:
                print(f"       {line}")

    report = build_report(manifest, results)
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, indent=1), encoding="utf-8")

    mismatches = [result for result in results if not result["ok"]]
    print(f"\n{report['measured']} files, {len(mismatches)} different from the declaration: "
          f"{json.dumps(report['classes'], sort_keys=True)}")
    return 1 if mismatches else 0


if __name__ == "__main__":
    sys.exit(main())
