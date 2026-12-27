#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Export the scene corpus with the reference Blender and compare with the golden file.

    tests/exporters/run.py --write     # regenerate tests/exporters/golden.json
    tests/exporters/run.py             # the gate: every hash must match
    tests/exporters/run.py --list      # what the corpus covers, and why

What a golden file is allowed to say: the canonical bytes of an export, per scene and format,
plus the notes listing everything that was canonicalised on the way. What it must never say:
"these bytes came out differently and something else about them matched". A hash that has
changed is a regression until someone explains it - that is the entire value of the file.

The comparison is deliberately noisy about *where* a difference is: per file (glTF has a JSON
document and a binary buffer, and "the .bin changed" is a different bug than "the generator
string changed"), with both canonical byte sizes and both count dictionaries printed.
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from bpy_env import blender_environment, choose_python  # noqa: E402

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parents[1]
GOLDEN = HERE / "golden.json"
CHILD = HERE / "export_scene.py"
MARKER = "SCULPER_EXPORT_RESULT "


def scenes_module():
    """`scenes.py` imports bpy only inside its builders, so this works without Blender."""
    sys.path.insert(0, str(HERE))
    import scenes  # noqa: E402

    return scenes


def measure(python: str, scene: str, formats: list[str], work: Path,
            environment: dict[str, str], timeout: float = 300.0) -> dict:
    spec = work / f"spec-{scene}.json"
    spec.write_text(json.dumps({"scene": scene, "out": str(work), "formats": formats}),
                    encoding="utf-8")
    completed = subprocess.run([python, str(CHILD), str(spec)], capture_output=True, text=True,
                               env=environment, timeout=timeout, check=False)
    for line in completed.stdout.splitlines():
        if line.startswith(MARKER):
            return json.loads(line[len(MARKER):])
    tail = (completed.stderr.strip() or completed.stdout.strip() or "no output").splitlines()
    return {"scene": scene, "formats": {}, "scene_stats": {},
            "error": {"stage": "process", "type": "NoResult", "message": tail[-1][:400]}}


def load_golden(path: Path) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def differences(measured: dict, expected: dict | None) -> list[str]:
    """Every reason this measurement disagrees with the golden file, in words."""
    problems: list[str] = []
    if measured.get("error"):
        error = measured["error"]
        problems.append(f"scene failed in {error['stage']}: {error['type']}: "
                        f"{error['message'].splitlines()[0][:160]}")
        return problems
    for fmt, observed in measured["formats"].items():
        if "environment" in observed:
            continue  # not measurable with this interpreter; the report says why
        if "error" in observed:
            error = observed["error"]
            problems.append(f"{fmt}: {error['stage']} failed: {error['type']}: "
                            f"{error['message'].splitlines()[0][:160]}")
            continue
        if expected is None:
            problems.append(f"{fmt}: not in the golden file")
            continue
        golden = expected.get("formats", {}).get(fmt)
        if golden is None:
            problems.append(f"{fmt}: not in the golden file")
            continue
        for name, digest in observed["sha256"].items():
            want = golden["sha256"].get(name)
            if want is None:
                problems.append(f"{fmt}/{name}: present now, absent in the golden file")
            elif want != digest:
                problems.append(
                    f"{fmt}/{name}: sha256 {digest[:12]}… != {want[:12]}… "
                    f"({observed['sizes'][name]} vs {golden['sizes'].get(name)} bytes; "
                    f"counts {observed['counts']} vs {golden.get('counts')})")
        for name in golden["sha256"]:
            if name not in observed["sha256"]:
                problems.append(f"{fmt}/{name}: in the golden file, gone now")
        if sorted(observed.get("notes", [])) != sorted(golden.get("notes", [])):
            # The note list *is* the normalisation contract. If it changed, either the
            # canonicaliser changed (then the golden file must be regenerated on purpose) or
            # the exporter now writes something new that has to be canonicalised away.
            added = sorted(set(observed.get("notes", [])) - set(golden.get("notes", [])))
            removed = sorted(set(golden.get("notes", [])) - set(observed.get("notes", [])))
            problems.append(f"{fmt}: canonicalisation notes changed (now: {added}; "
                            f"before: {removed})")
        stats = measured.get("scene_stats", {})
        if stats != expected.get("scene", {}).get("stats"):
            problems.append(f"scene stats {stats} != {expected.get('scene', {}).get('stats')}")
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--write", action="store_true", help="regenerate the golden file")
    parser.add_argument("--check", action="store_true", help="the gate (default)")
    parser.add_argument("--list", action="store_true", help="print the corpus coverage")
    parser.add_argument("--golden", type=Path, default=GOLDEN)
    parser.add_argument("--python", default=choose_python(os.environ.get("SCULPER_BLENDER_PYTHON")))
    parser.add_argument("--only", action="append", default=[], metavar="SCENE")
    parser.add_argument("--format", action="append", default=[], metavar="FMT")
    parser.add_argument("--keep", type=Path, metavar="DIR",
                        help="keep the raw and canonical exports here instead of a temp dir")
    parser.add_argument("--report", type=Path, help="write the measurement as JSON")
    args = parser.parse_args(argv)

    scenes = scenes_module()
    formats = args.format or list(__import__("normalize").FORMATS)
    selected = args.only or list(scenes.SCENES)

    if args.list:
        for name in scenes.SCENES:
            print(f"{name:<12} {scenes.PURPOSE[name]}")
        print(f"\n{len(scenes.SCENES)} scenes × {len(formats)} formats = "
              f"{len(scenes.SCENES) * len(formats)} golden pairs")
        return 0

    if not (Path(args.python).exists() or __import__("shutil").which(args.python)):
        print(f"exporters: {args.python} does not exist - pass --python or set "
              f"SCULPER_BLENDER_PYTHON", file=sys.stderr)
        return 1

    expected = load_golden(args.golden) if args.golden.exists() else {}
    if not args.write and not expected:
        print(f"exporters: {args.golden} does not exist - run with --write first", file=sys.stderr)
        return 1

    environment = blender_environment()
    work = args.keep or Path(tempfile.mkdtemp(prefix="sculper-exports-"))
    work.mkdir(parents=True, exist_ok=True)

    measured: dict[str, dict] = {}
    failures = 0
    for scene in selected:
        result = measure(args.python, scene, formats, work, environment)
        result["blender"] = result.get("blender", expected.get("blender"))
        measured[scene] = result
        if args.write:
            print(f"wrote  {scene:<12} " + ", ".join(sorted(result["formats"])))
            continue
        skipped = {fmt: data["environment"] for fmt, data in result["formats"].items()
                   if "environment" in data}
        if skipped:
            print(f"skip   {scene:<12} " + "; ".join(f"{fmt}: {why}"
                                                     for fmt, why in sorted(skipped.items())))
        problems = differences(result, expected.get("scenes", {}).get(scene))
        if problems:
            failures += 1
            print(f"FAIL   {scene}")
            for problem in problems:
                print(f"       {problem}")
        else:
            print(f"ok     {scene:<12} " + ", ".join(sorted(result["formats"])))

    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps({"blender": expected.get("blender"),
                                           "scenes": measured}, indent=1), encoding="utf-8")

    if args.write:
        # Merged, not replaced. `--only` is how a new scene is added, and a partial write that
        # silently deleted the other eight scenes would be a golden file that gets smaller
        # every time somebody uses it correctly.
        golden = load_golden(args.golden) if args.golden.exists() else {
            "schema": 1,
            "blender": None,
            "formats": [],
            "note": ("Canonical exports of the scene corpus, produced by the pinned reference "
                     "Blender. A hash changing means the exporter changed its output; the notes "
                     "list what was canonicalised, so a difference in a note is a difference in "
                     "what the format is allowed to vary, not in the export."),
            "scenes": {},
        }
        golden["blender"] = (measured[selected[0]].get("blender") if measured
                             else golden.get("blender"))
        golden["formats"] = sorted(set(golden.get("formats", [])) | set(formats))
        for scene, result in measured.items():
            golden.setdefault("scenes", {})[scene] = {
                "purpose": scenes.PURPOSE.get(scene, ""),
                "environment": result.get("environment", "") or None,
                "scene": {"stats": result.get("scene_stats", {})},
                "formats": {fmt: {key: value for key, value in data.items()
                                  if key in ("sha256", "sizes", "notes", "counts", "raw_sizes",
                                             "environment")}
                            for fmt, data in result["formats"].items() if "error" not in data},
            }
        for scene, result in measured.items():
            for fmt, data in result["formats"].items():
                if "error" in data:
                    golden["scenes"][scene].setdefault("errors", {})[fmt] = data["error"]
                elif "environment" in data and "sha256" not in data:
                    # Never drop a hash that another interpreter could produce. The CI job has
                    # a complete CPython and writes the glTF entries; a local --write would
                    # otherwise delete them and the next CI run would call that "not in the
                    # golden file" - the golden file would rot in the direction of whatever
                    # machine ran last.
                    previous = (expected.get("scenes", {}).get(scene, {}).get("formats", {})
                                .get(fmt))
                    golden["scenes"][scene].setdefault("pending", {})[fmt] = data["environment"]
                    if previous:
                        golden["scenes"][scene]["formats"][fmt] = previous
                        golden["scenes"][scene]["pending"][fmt] += " (hash kept from CI)"
        for scene, result in measured.items():
            for fmt, data in result["formats"].items():
                if "error" in data:
                    golden["scenes"][scene].setdefault("errors", {})[fmt] = data["error"]
                elif "environment" in data and "sha256" not in data:
                    # Never drop a hash that another interpreter could produce. The CI job has
                    # a complete CPython and writes the glTF entries; a local --write would
                    # otherwise delete them and the next CI run would call that "not in the
                    # golden file" - the golden file would rot in the direction of whatever
                    # machine ran last.
                    previous = (expected.get("scenes", {}).get(scene, {}).get("formats", {})
                                .get(fmt))
                    golden["scenes"][scene].setdefault("pending", {})[fmt] = data["environment"]
                    if previous:
                        golden["scenes"][scene]["formats"][fmt] = previous
                        golden["scenes"][scene]["pending"][fmt] += " (hash kept from CI)"
        args.golden.write_text(json.dumps(golden, indent=1, ensure_ascii=False) + "\n",
                               encoding="utf-8")
        print(f"\n{args.golden.relative_to(REPO_ROOT)} written: {len(measured)} scenes, "
              f"{sum(len(r['formats']) for r in measured.values())} format exports")
        return 0

    pairs = sum(len(r["formats"]) for r in measured.values())
    print(f"\n{len(measured)} scenes, {pairs} format exports, {failures} with differences")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
