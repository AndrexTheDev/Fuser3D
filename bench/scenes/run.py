#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the scene corpus and compare it with the recorded reference.

    bench/scenes/run.py --list                  what the corpus contains and why
    bench/scenes/run.py                         the gate: build, measure, compare
    bench/scenes/run.py --record                rewrite reference.json
    bench/scenes/run.py --record --only io_100mb --scale 1   the lab, with more RAM

Exit codes: 0 everything matches, 1 a scene does not, 3 nothing was compared (no reference
file, or no Blender that can be imported). 3 is not 0: a corpus that was not measured must not
look like a corpus that passed.

What is compared, and what is deliberately not:

* **measured vs plan** - `scenes.counts()` vs the numbers read back from Blender. Both come
  from this repository, so agreement proves the builder built what its own plan promised.
* **measured vs reference** - the recorded stats of a previous run. This is what breaks when a
  Blender update or an edit changes the corpus, and it is the reason the numbers are committed.
* **load vs build** - the stats after saving and re-opening the file. Equal, or the scene lost
  something on the way through the writer.
* **file size vs target** - only for `io_100mb`, whose entire purpose is a 100 MB file.
* **frame times** - never. Wall-clock on a shared CI runner is not a fact about a scene; the
  timings are recorded as observations and printed, and the budget contract (`bench/budgets.yaml`)
  judges them on the lab machine.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(ROOT / "tests"))

import scenes  # noqa: E402
import bpy_env  # noqa: E402

REFERENCE = HERE / "reference.json"
CHILD = HERE / "build_scene.py"
MARKER = "SCULPER_SCENE_RESULT "
OUT = ROOT / ".cache" / "scenes"

PLAN_KEYS = ("objects", "unique_meshes", "vertices", "polygons", "triangles", "materials",
             "lights", "bones", "keyframe_points", "images", "texture_mib", "shape_keys")


def canonical(stats: dict) -> str:
    """A hash over the numbers that describe the corpus, so one line says 'unchanged'."""
    payload = {key: stats[key] for key in sorted(stats) if key != "file_bytes"}
    return hashlib.sha256(json.dumps(payload, sort_keys=True).encode()).hexdigest()[:16]


def build(scene: str, scale: float, out: Path, python: str, timeout: float) -> dict:
    """Run one scene in its own Blender process and return its result payload."""
    command = [python, str(CHILD), "--scene", scene, "--scale", repr(scale), "--out", str(out)]
    environment = bpy_env.blender_environment()
    try:
        completed = subprocess.run(command, capture_output=True, text=True,
                                   env=environment, timeout=timeout, check=False)
    except subprocess.TimeoutExpired:
        return {"scene": scene, "scale": scale, "error": f"no result after {timeout:.0f}s"}
    payload = None
    for line in completed.stdout.splitlines():
        if line.startswith(MARKER):
            payload = json.loads(line[len(MARKER):])
    if payload is None:
        tail = (completed.stdout + completed.stderr).strip().splitlines()[-1:] or ["no output"]
        return {"scene": scene, "scale": scale,
                "error": f"no result line (exit {completed.returncode}): {tail[0][:200]}"}
    return payload


def differences(measured: dict, expected: dict, keys: tuple[str, ...]) -> list[str]:
    """Every compared key whose value differs, with both numbers."""
    problems = []
    for key in keys:
        if key not in expected:
            continue
        left, right = measured.get(key), expected[key]
        if isinstance(left, float) or isinstance(right, float):
            if left is None or abs(float(left) - float(right)) > 1e-6:
                problems.append(f"{key}: {left} != {right}")
        elif left != right:
            problems.append(f"{key}: {left} != {right}")
    return problems


def verdict(scene: str, scale: float, result: dict, reference: dict | None) -> tuple[bool, list[str]]:
    """Does this build match its plan, its reference and its own round trip?"""
    if result.get("error"):
        return False, [result["error"]]
    built, loaded = result.get("built") or {}, result.get("loaded") or {}
    problems = []

    plan = scenes.counts(scene, scale)
    plan_view = dict(plan, unique_meshes=plan.get("meshes", 0))
    problems += [f"plan {problem}" for problem in differences(loaded, plan_view, PLAN_KEYS)]

    for key in scenes.COMPARED:
        if built.get(key) != loaded.get(key):
            problems.append(f"round trip changed {key}: {built.get(key)} -> {loaded.get(key)}")

    if reference is not None:
        # `file_bytes` is deliberately not part of the contract: Blender's writer emits a slightly
        # different size on every run (133 180 vs 133 162 bytes for the same scene), so a size
        # that moves by one percent means nothing. The io scene is judged by its target instead.
        problems += [f"reference {problem}"
                     for problem in differences(loaded, reference.get("stats") or {},
                                                scenes.COMPARED)]

    if scene == "io_100mb":
        target = scenes.TARGETS["io_100mb"]["file_mib"] * scale * 2 ** 20
        size = loaded.get("file_bytes") or 0
        if not target * 0.9 <= size <= target * 1.1:
            problems.append(f"file size {size / 2 ** 20:.1f} MiB is not within 10 % "
                            f"of the {target / 2 ** 20:.0f} MiB target")

    return not problems, problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--list", action="store_true", help="what the corpus contains")
    parser.add_argument("--record", action="store_true", help="write reference.json")
    parser.add_argument("--only", help="comma separated scene names")
    parser.add_argument("--scale", type=float, help="override the recorded scale (with --record)")
    parser.add_argument("--limited", help="why a scene is recorded below its budget size")
    parser.add_argument("--out", type=Path, default=OUT, help="where the .blend files go")
    parser.add_argument("--reference", type=Path, default=REFERENCE)
    parser.add_argument("--python", help="interpreter that can import bpy")
    parser.add_argument("--report", type=Path, help="write the per-scene result as JSON")
    parser.add_argument("--timeout", type=float, default=900.0)
    parser.add_argument("--verbose", "-v", action="store_true")
    args = parser.parse_args(argv)

    selected = ([name.strip() for name in args.only.split(",") if name.strip()]
                if args.only else list(scenes.BUILDERS))
    for name in selected:
        if name not in scenes.BUILDERS:
            parser.error(f"unknown scene {name!r}; known: {', '.join(sorted(scenes.BUILDERS))}")

    reference = {}
    if args.reference.exists():
        reference = json.loads(args.reference.read_text()).get("scenes", {})
    elif not args.record and not args.list:
        print(f"no reference file at {args.reference} - nothing to compare against")
        return 3

    if args.list:
        print(f"{'scene':14} {'scale':>5}  contents")
        for name in selected:
            entry = reference.get(name, {})
            scale = args.scale if args.scale is not None else entry.get("scale", 1.0)
            plan = scenes.counts(name, scale)
            numbers = ", ".join(f"{key}={value}" for key, value in scenes.TARGETS[name].items())
            limited = f"  [limited: {entry['limited']}]" if entry.get("limited") else ""
            print(f"{name:14} {scale:5.2f}  {numbers}{limited}")
            if args.verbose:
                print(f"{'':14} {'':5}  built: "
                      + ", ".join(f"{key}={plan[key]}" for key in PLAN_KEYS if plan.get(key)))
        return 0

    if args.scale is not None and not args.record:
        parser.error("--scale only makes sense with --record: a comparison uses the recorded scale")
    if args.record and args.scale is not None and args.scale < 1.0 and not args.limited:
        # A scene recorded at 1 % is a smaller scene. That is allowed - the recording machine has
        # 3 GB - but it is not allowed to happen silently: the reason is written into the entry.
        parser.error("recording below scale 1 needs --limited with the reason")

    python = bpy_env.choose_python(args.python)
    recorded: dict[str, dict] = {}
    failed: list[str] = []
    versions: set[str] = set()
    started = time.time()
    for name in selected:
        entry = reference.get(name, {})
        scale = args.scale if args.scale is not None else entry.get("scale", 1.0)
        blend = args.out / f"{name}.blend"
        result = build(name, scale, blend, python, args.timeout)
        if result.get("error"):
            failed.append(name)
            print(f"fail   {name:14} {result['error']}")
            continue
        expectation = None if args.record else (entry or None)
        ok, problems = verdict(name, scale, result, expectation)
        loaded = result.get("loaded", {})
        if result.get("blender"):
            versions.add(result["blender"])
        if args.record and not ok:
            # A scene that does not contain what its plan says must never become the reference:
            # recording it would turn a broken corpus into the definition of "unchanged".
            failed.append(name)
            print(f"fail   {name:14} scale {scale:<5g} not recorded")
            for problem in problems:
                print(f"         {problem}")
            continue
        if args.record:
            entry = {"scale": scale, "stats": loaded, "stats_sha256": canonical(loaded),
                     "seconds": {key: result.get(key) for key in
                                 ("seconds_build", "seconds_save", "seconds_load")}}
            reason = (args.limited if args.limited is not None
                      else reference.get(name, {}).get("limited", ""))
            if reason:
                entry["limited"] = reason
            recorded[name] = entry
            print(f"record {name:14} scale {scale:<5g} {canonical(loaded)} "
                  f"triangles={loaded.get('triangles')} objects={loaded.get('objects')}")
        elif ok:
            print(f"ok     {name:14} scale {scale:<5g} {canonical(loaded)} "
                  f"{result.get('seconds_build', 0):.1f}s")
        else:
            failed.append(name)
            print(f"fail   {name:14} scale {scale:<5g}")
            for problem in problems:
                print(f"         {problem}")
        if args.verbose and result.get("loaded"):
            print("         " + ", ".join(f"{key}={loaded.get(key)}" for key in PLAN_KEYS))

    report = {"schema": 1, "seconds": round(time.time() - started, 1),
              "scenes": {name: recorded[name] for name in recorded}, "failed": failed}
    if args.report:
        args.report.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")

    if args.record:
        if failed:
            # All or nothing: a half-updated reference mixes scenes recorded at different scales
            # and loses the ability to say which numbers came from where.
            print(f"nothing written: {len(failed)} scene(s) did not meet their plan "
                  f"({', '.join(failed)})")
            return 1
        document = {"schema": 1}
        if args.reference.exists():
            document = json.loads(args.reference.read_text())
        document.setdefault("scenes", {})
        document["scenes"].update(recorded)
        document["schema"] = 1
        document.setdefault("note", (
            "Recorded by bench/scenes/run.py --record on the reference Blender. The stats are "
            "the contract; the seconds are observations and are not compared. `limited` marks a "
            "scene that was recorded below its budget size because the recording machine could "
            "not hold it - it says why, and the lab records it at scale 1."))
        document["blender"] = {
            "module": sorted(versions)[0] if versions else document.get("blender", {}).get("module", ""),
            "commit": "5f2fd03c4701bff02694e06c861d9a4658155710"}
        args.reference.write_text(json.dumps(document, indent=2, sort_keys=True) + "\n")
        print(f"wrote {args.reference} ({len(document['scenes'])} scenes)")
        return 0

    if failed:
        print(f"{len(selected)} scenes, {len(failed)} different from plan or reference: "
              f"{', '.join(failed)}")
        return 1
    print(f"{len(selected)} scenes, 0 different from plan and reference")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
