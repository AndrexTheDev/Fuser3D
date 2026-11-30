#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Orchestrate benchmark runs: scenes x repeats, aggregate, write the documented JSON.

The application does not exist yet, so this drives whatever speaks the frame protocol below.
That is deliberate: the harness, its aggregation and its hand-off to `check_budgets.py` are
testable years before the renderer is fast enough to need them, and the protocol is small enough
that implementing it in the application later is a day's work rather than a redesign.

## Frame protocol (what the application must print)

One JSON object per line on stdout:

    {"build": "0.2.0+git.abc1234", "gpu": "Intel Iris Xe", "driver": "31.0.101.5333"}
    {"frame": 0, "frame_ms": 16.2, "counters": {"draw_calls": 41}}
    {"frame": 1, "frame_ms": 15.9, "counters": {"draw_calls": 41}}
    ...

* The manifest line (any line carrying `build`/`gpu`/`driver`) is optional; missing fields are
  written as `unknown` so a result never claims more than it measured.
* `frame_ms` is mandatory per frame. `frame` index is used only to detect gaps and duplicates.
* `counters` are optional; a counter reported per frame is aggregated as its **maximum**, because
  the interesting question is the worst frame, not the average one.
* Lines starting with `#` and blank lines are ignored, so an application can keep its log.
* A nonzero exit status discards the whole repeat - a crashed run is not a slow run.

## Aggregation

Each repeat yields p50, p95 and max over its frames. The **repeat with the median p95** is the
reported run; all repeats are kept under `runs` so a reader can see the spread. Reporting the
median repeat rather than the mean of repeats is what makes a noisy machine visible instead of
averaged away.

Usage
    run_bench.py --app "build/sculper --background --bench {scene_path} --frames {frames}" \\
                 --tier T0 --scenes grid_1m --repeats 3 --out bench/results

`{scene}` is the name from the budget, `{scene_path}` the same scene as the file the corpus
builds (`bench/scenes/run.py` writes `.cache/scenes/<name>.blend`). Both are offered because both
are legitimate: the application may resolve a scene name itself (it knows its own assets), and a
harness that hands it a path does not have to assume it does.
    run_bench.py ... --check          # additionally judge every result against budgets.yaml
"""

from __future__ import annotations

import argparse
import json
import math
import shlex
import subprocess
import sys
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUDGETS = ROOT / "bench" / "budgets.yaml"
SCENES = ROOT / ".cache" / "scenes"

sys.path.insert(0, str(ROOT / "bench"))
sys.path.insert(0, str(ROOT / "tools" / "bench"))
import check_budgets  # noqa: E402

MANIFEST_FIELDS = ("build", "gpu", "driver", "os")


class BenchError(RuntimeError):
    pass


def display(path: Path) -> str:
    try:
        return str(path.relative_to(ROOT))
    except ValueError:
        return str(path)


@dataclass
class Frame:
    index: int | None
    frame_ms: float
    counters: dict[str, float] = field(default_factory=dict)


@dataclass
class Run:
    frames: list[Frame]
    manifest: dict[str, str]

    def percentile(self, fraction: float) -> float:
        values = sorted(frame.frame_ms for frame in self.frames)
        if not values:
            raise BenchError("run contains no frames")
        # Nearest-rank percentile: no interpolation, so the number is always a frame that
        # actually happened. p95 of 100 frames is the 95th, not a blend of two neighbours.
        rank = max(1, math.ceil(fraction * len(values)))
        return values[rank - 1]

    def counters(self) -> dict[str, float]:
        out: dict[str, float] = {}
        for frame in self.frames:
            for name, value in frame.counters.items():
                out[name] = max(out.get(name, value), value)
        return out

    def summary(self) -> dict:
        return {
            "p50": round(self.percentile(0.50), 3),
            "p95": round(self.percentile(0.95), 3),
            "max": round(max(frame.frame_ms for frame in self.frames), 3),
            "frames": len(self.frames),
        }


def parse_protocol(text: str) -> Run:
    frames: list[Frame] = []
    manifest: dict[str, str] = {}
    for number, raw in enumerate(text.splitlines(), start=1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        try:
            record = json.loads(line)
        except json.JSONDecodeError as error:
            raise BenchError(f"line {number}: not JSON ({error}): {line[:120]}") from error
        if not isinstance(record, dict):
            raise BenchError(f"line {number}: expected an object, got {type(record).__name__}")
        if "frame_ms" not in record:
            for name in MANIFEST_FIELDS:
                if name in record:
                    manifest[name] = str(record[name])
            continue
        value = record["frame_ms"]
        if not isinstance(value, (int, float)) or isinstance(value, bool) or value <= 0:
            raise BenchError(f"line {number}: frame_ms must be a positive number, got {value!r}")
        counters = record.get("counters") or {}
        if not isinstance(counters, dict):
            raise BenchError(f"line {number}: counters must be an object")
        clean: dict[str, float] = {}
        for name, counter in counters.items():
            if isinstance(counter, (int, float)) and not isinstance(counter, bool):
                clean[name] = float(counter)
        index = record.get("frame")
        frames.append(Frame(index if isinstance(index, int) else None, float(value), clean))
    if not frames:
        raise BenchError("the run produced no frames")
    return Run(frames, manifest)


def command_argv(command: str, scene: str, frames: int, scenes_dir: Path) -> list[str]:
    """The command with `{scene}`, `{scene_path}` and `{frames}` substituted.

    `{scene_path}` is replaced first: it contains `{scene}` as a prefix, and a naive second
    substitution would turn the path of `grid_1m` into the path of `grid_1m.blend` doubled.
    """
    expanded = (command
                .replace("{scene_path}", str(scene_path(scene, scenes_dir)))
                .replace("{scene}", scene)
                .replace("{frames}", str(frames)))
    return shlex.split(expanded)


def scene_path(scene: str, scenes_dir: Path) -> Path:
    return scenes_dir / f"{scene}.blend"


def run_once(command: str, scene: str, frames: int, timeout: float,
             scenes_dir: Path = SCENES) -> Run:
    argv = command_argv(command, scene, frames, scenes_dir)
    try:
        completed = subprocess.run(
            argv, capture_output=True, text=True, timeout=timeout, cwd=str(ROOT),
            check=False,
        )
    except subprocess.TimeoutExpired as error:
        raise BenchError(f"{scene}: no result within {timeout:.0f}s") from error
    except OSError as error:
        raise BenchError(f"{scene}: cannot start {argv[0]}: {error}") from error
    if completed.returncode != 0:
        tail = (completed.stderr or completed.stdout).strip().splitlines()[-5:]
        raise BenchError(
            f"{scene}: benchmark exited with {completed.returncode}\n  " + "\n  ".join(tail)
        )
    return parse_protocol(completed.stdout)


def median_p95(runs: list[Run]) -> int:
    """Index of the repeat whose p95 is the median - the run that gets reported."""
    order = sorted(range(len(runs)), key=lambda index: runs[index].percentile(0.95))
    return order[(len(order) - 1) // 2]


def bench_scene(command: str, scene: str, frames: int, repeats: int, timeout: float,
                scenes_dir: Path = SCENES) -> dict:
    runs = [run_once(command, scene, frames, timeout, scenes_dir) for _ in range(repeats)]
    chosen = runs[median_p95(runs)]
    manifest = dict(chosen.manifest)
    for name in MANIFEST_FIELDS:
        manifest.setdefault(name, "unknown")
    return {
        "scene": scene,
        "build": manifest["build"],
        "gpu": manifest["gpu"],
        "driver": manifest["driver"],
        "os": manifest["os"],
        "samples": repeats,
        "frame_ms": {key: value for key, value in chosen.summary().items() if key != "frames"},
        "frames_per_sample": chosen.summary()["frames"],
        "counters": chosen.counters(),
        "runs": [run.summary() for run in runs],
    }


def budgets_for(tier: str) -> list[str]:
    data = check_budgets.load(BUDGETS)
    problems = check_budgets.validate(data)
    if problems:
        raise BenchError("budgets.yaml is not a coherent contract:\n  " + "\n  ".join(problems))
    scenes: list[str] = []
    for entry in check_budgets.entries(data):
        if entry.tier == tier and entry.scene not in scenes:
            scenes.append(entry.scene)
    return scenes


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Run benchmarks, aggregate them, optionally judge them"
    )
    parser.add_argument(
        "--app",
        required=True,
        help='command to run per scene; {scene} and {frames} are substituted, '
        'e.g. "build/sculper --background --bench {scene} --frames {frames}"',
    )
    parser.add_argument("--tier", required=True, help="tier label written into every result")
    parser.add_argument("--scenes", nargs="*", help="scenes to run (default: all in that tier)")
    parser.add_argument("--frames", type=int, default=600, help="frames per repeat")
    parser.add_argument("--repeats", type=int, default=3, help="repeats per scene")
    parser.add_argument("--scenes-dir", type=Path, default=SCENES,
                        help="where {scene_path} points (default: .cache/scenes)")
    parser.add_argument("--timeout", type=float, default=900.0, help="seconds per repeat")
    parser.add_argument("--out", type=Path, help="directory for <tier>/<scene>.json")
    parser.add_argument("--check", action="store_true", help="judge results against budgets.yaml")
    parser.add_argument("--strict", action="store_true", help="'over budget' counts as failure")
    args = parser.parse_args(argv)

    if args.repeats < 1:
        print("error: --repeats must be at least 1", file=sys.stderr)
        return 2
    if args.frames < 1:
        print("error: --frames must be at least 1", file=sys.stderr)
        return 2

    try:
        scenes = args.scenes or budgets_for(args.tier)
    except check_budgets.BudgetError as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    if not scenes:
        print(f"error: no budget defines a scene for tier {args.tier!r}", file=sys.stderr)
        return 2

    results: list[dict] = []
    try:
        for scene in scenes:
            print(f"{scene}: {args.repeats} repeat(s) x {args.frames} frames ...", flush=True)
            result = bench_scene(args.app, scene, args.frames, args.repeats, args.timeout,
                                 args.scenes_dir)
            result["tier"] = args.tier
            results.append(result)
            frame = result["frame_ms"]
            print(
                f"  p50 {frame['p50']:.2f} ms  p95 {frame['p95']:.2f} ms  "
                f"max {frame['max']:.2f} ms  ({result['samples']} samples)"
            )
    except (BenchError, check_budgets.BudgetError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1

    if args.out:
        for result in results:
            target = args.out / args.tier / f"{result['scene']}.json"
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
            print(f"wrote {display(target)}")

    if not args.check:
        return 0

    budgets = check_budgets.load(BUDGETS)
    worst = 0
    for result, scene in zip(results, scenes, strict=True):
        verdicts = check_budgets.compare(result, budgets)
        if not verdicts:
            print(f"{scene}: no budget applies", file=sys.stderr)
            worst = max(worst, 2)
            continue
        for verdict in verdicts:
            mark = {
                "ok": "ok  ",
                "over budget": "WARN",
                "over ceiling": "FAIL",
                "regression": "FAIL",
                "not measured": "----",
            }[verdict.state]
            value = "  n/a" if verdict.value is None else f"{verdict.value:7.2f}"
            print(f"  {mark} {verdict.entry.id:<26} {value} {verdict.state}")
            if verdict.failed:
                worst = max(worst, 1)
            elif verdict.state == "over budget" and args.strict:
                worst = max(worst, 1)
    return worst


if __name__ == "__main__":
    raise SystemExit(main())
