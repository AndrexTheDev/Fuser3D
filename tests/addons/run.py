#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the add-on corpus against a real Blender and compare with what was declared.

    # everything that is cached or bundled (no network)
    .toolchain/python313/bin/python3.13 tests/addons/run.py --offline

    # the bundled thirteen only - this is what the CI job runs
    .toolchain/python313/bin/python3.13 tests/addons/run.py --bundled-only

    # fetch the pinned tarballs, then measure all forty
    python3 tests/addons/fetch.py
    .toolchain/python313/bin/python3.13 tests/addons/run.py

Exit codes: 0 every measured add-on behaved as declared, 1 a difference or an unusable
corpus, 2 the corpus file could not be read.

The important part is not the number of green rows, it is that a row cannot turn red
without someone noticing: `expect` in `corpus.json` is a claim about a *pinned commit*,
and this script is the only thing allowed to disagree with it.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import corpus as corpus_mod  # noqa: E402
from harness import MARKER, classify  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[2]
DEFAULT_CORPUS = Path(__file__).resolve().parent / "corpus.json"
DEFAULT_HARNESS = Path(__file__).resolve().parent / "harness.py"
ENV_SCRIPT = REPO_ROOT / "tools" / "compat" / "headless" / "stub_libs.py"


def choose_python(override: str | None, toolchain: Path, fallback: str) -> str:
    """Which interpreter has `bpy`: the one named, else the repository's, else this one.

    The fallback is not politeness. In this container `bpy` is installed into
    `.toolchain/python313`; on a CI runner it is installed from PyPI into the
    `setup-python` interpreter, and there is no `.toolchain` at all. A hard-coded path made
    the gate die in `subprocess.Popen` with a stack trace about file descriptors, which is
    a memorable way to learn that a default should be a lookup.
    """
    if override:
        return override
    return str(toolchain) if toolchain.exists() else fallback


def parse_print_env(text: str) -> dict[str, str]:
    """`export K=V` lines, as emitted by stub_libs.py --print-env."""
    environment: dict[str, str] = {}
    for line in text.splitlines():
        line = line.strip()
        if not line.startswith("export "):
            continue
        key, _, value = line[len("export "):].partition("=")
        if key:
            environment[key.strip()] = value.strip()
    return environment


def blender_environment(base: dict[str, str] | None = None) -> dict[str, str]:
    """Environment in which `import bpy` works.

    Asked from the toolchain instead of hard-coded: the paths depend on whether the wheel
    was unpacked with stubs (container) or installed cleanly (machine with X11/GL).
    """
    environment = dict(os.environ if base is None else base)
    try:
        text = subprocess.run([sys.executable, str(ENV_SCRIPT), "--print-env"],
                              capture_output=True, text=True, timeout=120).stdout
    except Exception:
        text = ""
    for key, value in parse_print_env(text).items():
        previous = environment.get(key, "")
        environment[key] = f"{value}{os.pathsep}{previous}" if previous else value
    return environment


def scripts_dir(python: str, environment: dict[str, str]) -> tuple[str | None, str]:
    """Where this bpy keeps its scripts (`addons_core`) - asked, not guessed.

    Returns (path, why_not). The reason matters: "cannot ask for its scripts directory" on a
    runner is almost always `import bpy` failing on a missing X11/GL library, and printing
    the interpreter's last line turns a bare exit code into a diagnosis.
    """
    code = "import bpy; print(bpy.utils.system_resource('SCRIPTS'))"
    result = subprocess.run([python, "-c", code], capture_output=True, text=True,
                            env=environment, timeout=300)
    if result.returncode != 0:
        lines = (result.stderr.strip() or result.stdout.strip() or "no output").splitlines()
        return None, f"{python} could not import bpy: {lines[-1][:300]}"
    text = result.stdout.strip().splitlines()
    return (text[-1], "") if text else (None, f"{python} printed nothing")


def run_one(python: str, harness: Path, spec: dict, environment: dict[str, str],
            timeout: float) -> dict:
    handle = tempfile.NamedTemporaryFile("w", suffix=".json", delete=False, encoding="utf-8")
    try:
        json.dump(spec, handle)
        handle.close()
        try:
            completed = subprocess.run([python, str(harness), handle.name],
                                       capture_output=True, text=True, env=environment,
                                       timeout=timeout)
        except subprocess.TimeoutExpired:
            return {"slug": spec["slug"], "class": "timeout",
                    "error": {"stage": "process", "type": "Timeout",
                              "message": f"no result after {timeout:.0f}s", "traceback": ""},
                    "seconds": timeout}
        for line in completed.stdout.splitlines():
            if line.startswith(MARKER):
                return json.loads(line[len(MARKER):])
        return {
            "slug": spec["slug"],
            "class": "crash",
            "error": {"stage": "process", "type": "NoResult",
                      "message": (completed.stderr.strip().splitlines() or ["no output"])[-1][:500],
                      "traceback": ""},
            "seconds": 0.0,
        }
    finally:
        os.unlink(handle.name)


def build_report(blender: str, measurements: list[dict], skipped: list[dict]) -> dict:
    """The verdict as data: which add-ons differ, what was measured, what was skipped and
    why. Skipped entries are listed with a reason instead of being counted as green."""
    classes: dict[str, int] = {}
    for measured in measurements:
        classes[measured["class"]] = classes.get(measured["class"], 0) + 1
    return {
        "blender": blender,
        "measured": len(measurements),
        "skipped": skipped,
        "failed": [m["slug"] for m in measurements if not m["ok"]],
        "classes": classes,
        "addons": measurements,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--corpus", type=Path, default=DEFAULT_CORPUS)
    parser.add_argument("--harness", type=Path, default=DEFAULT_HARNESS)
    parser.add_argument("--python", default=choose_python(
        os.environ.get("SCULPER_BLENDER_PYTHON"),
        REPO_ROOT / ".toolchain" / "python313" / "bin" / "python3.13", sys.executable))
    parser.add_argument("--only", action="append", default=[], metavar="SLUG")
    parser.add_argument("--bundled-only", action="store_true",
                        help="measure only what ships with the wheel (no network, CI)")
    parser.add_argument("--offline", action="store_true",
                        help="never download; third-party entries that are not cached are skipped")
    parser.add_argument("--timeout", type=float, default=180.0, metavar="SECONDS")
    parser.add_argument("--report", type=Path, help="write the full report as JSON here")
    parser.add_argument("--quiet", action="store_true")
    args = parser.parse_args(argv)

    try:
        loaded = corpus_mod.load(args.corpus)
    except (OSError, KeyError, ValueError, corpus_mod.CorpusError) as exception:
        print(f"corpus: {exception}", file=sys.stderr)
        return 2

    problems = corpus_mod.validate(loaded)
    if problems:
        for problem in problems:
            print(f"corpus: {problem}", file=sys.stderr)
        return 1

    if not (Path(args.python).exists() or shutil.which(args.python)):
        print(f"addons: {args.python} does not exist - pass --python or set "
              f"SCULPER_BLENDER_PYTHON", file=sys.stderr)
        return 1

    environment = blender_environment()
    selected = [a for a in loaded.addons
                if (not args.bundled_only or a.is_bundled)
                and (not args.only or a.slug in args.only)]

    scripts, reason = scripts_dir(args.python, environment)
    if scripts is None:
        print(f"addons: {reason}", file=sys.stderr)
        return 1

    measurements: list[dict] = []
    skipped: list[dict] = []
    for addon in selected:
        try:
            if addon.is_bundled:
                path = corpus_mod.bundled_dir(addon, scripts)
                if not path.is_dir():
                    skipped.append({"slug": addon.slug, "reason": f"{path} does not exist"})
                    continue
                spec = {"slug": addon.slug, "package": addon.package}
            else:
                if args.offline and not corpus_mod.tarball_path(addon).exists():
                    skipped.append({"slug": addon.slug, "reason": "not cached and --offline"})
                    continue
                source = corpus_mod.extract(addon, allow_download=not args.offline)
                workspace = Path(tempfile.mkdtemp(prefix=f"sculper-addons-{addon.slug}-"))
                corpus_mod.install(source, addon.package, workspace)
                spec = {"slug": addon.slug, "package": addon.package,
                        "scripts_dir": str(workspace)}
        except corpus_mod.CorpusError as exception:
            measurements.append({"slug": addon.slug, "class": "unavailable",
                                 "expected": addon.expect, "ok": False,
                                 "error": {"stage": "prepare", "type": "CorpusError",
                                           "message": str(exception), "traceback": ""},
                                 "seconds": 0.0})
            continue

        measured = run_one(args.python, args.harness, spec, environment, args.timeout)
        if measured.get("class") == "environment":
            skipped.append({"slug": addon.slug,
                            "reason": f"toolchain lacks {measured['error']['message']}"})
            continue
        measured["expected"] = addon.expect
        measured["class"] = measured.get("class") or classify(measured)
        measured["ok"] = measured["class"] == addon.expect
        measurements.append(measured)

    failed = [m for m in measurements if not m["ok"]]
    if not args.quiet:
        for measured in measurements:
            mark = "ok  " if measured["ok"] else "FAIL"
            error = measured.get("error") or {}
            detail = f"  {error.get('stage')}: {error.get('type')}: {error.get('message','').splitlines()[0][:90]}" if error else ""
            print(f"{mark} {measured['slug']:<28} {measured['class']:<14} "
                  f"expected {measured['expected']:<14} {measured['seconds']:5.2f}s{detail}")
        for entry in skipped:
            print(f"skip {entry['slug']:<28} {entry['reason']}")

    report = build_report(loaded.blender, measurements, skipped)
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, indent=1) + "\n", encoding="utf-8")

    print(f"\n{report['measured']} measured, {len(skipped)} skipped, {len(failed)} different "
          f"from the declaration: {json.dumps(report['classes'], sort_keys=True)}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
