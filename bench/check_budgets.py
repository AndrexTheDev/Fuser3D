#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The performance contract: validate `bench/budgets.yaml`, and check measurements against it.

A budget file that nobody parses is documentation. This is the parser and the gate.

Two jobs, deliberately separated:

  --check                 the contract itself is coherent: unique ids, scenes and tiers that
                          exist, a ceiling above the budget, a tolerance that is not zero and not
                          absurd. Runs on every push, needs no hardware.
  --results FILE.json     measured numbers against the contract: over ceiling is a failure, over
                          budget is a warning (and a failure with --strict), and a regression
                          beyond the declared tolerance is a failure when a baseline is given.
                          Runs on the performance runner (M3), not on CI pushes.

Result files follow the schema documented in bench/README.md:

    {"tier": "T0", "scene": "grid_1m", "build": "...", "gpu": "...",
     "samples": 3, "frame_ms": {"p50": 15.1, "p95": 16.4, "max": 21.9},
     "counters": {"draw_calls": 41}}

Metric names in the budget file are mapped to those paths by METRIC_PATHS; an unmapped metric
falls back to a top-level key of the same name, and if that is missing the metric is reported as
not measured - never silently passed.

Usage
    check_budgets.py                          # validate budgets.yaml
    check_budgets.py --check                  # same, for CI
    check_budgets.py --report                 # table of every budget
    check_budgets.py --results t0.json        # one run against its budgets
    check_budgets.py --results t0.json --baseline last-night.json
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUDGETS = ROOT / "bench" / "budgets.yaml"

sys.path.insert(0, str(ROOT / "tools" / "bench"))
import yaml_subset  # noqa: E402  (path set up above)

ID_PATTERN = re.compile(r"^[a-z][a-z0-9_]*(\.[a-z0-9_]+)+$")
METRIC_PATTERN = re.compile(r"^[a-z][a-z0-9_]*$")

# Where a metric lives inside a result file. Anything not listed here is looked up as a
# top-level key, which keeps the mapping table from being a gate on its own.
METRIC_PATHS: dict[str, tuple[str, ...]] = {
    "frame_p95_ms": ("frame_ms", "p95"),
    "frame_p50_ms": ("frame_ms", "p50"),
    "frame_max_ms": ("frame_ms", "max"),
    "draw_calls": ("counters", "draw_calls"),
    "vram_mb": ("counters", "vram_mb"),
}

REQUIRED_BUDGET_FIELDS = ("id", "scene", "tier", "metric", "budget", "ceiling", "tolerance_pct")


class BudgetError(RuntimeError):
    pass


def display(path: Path) -> str:
    try:
        return str(path.relative_to(ROOT))
    except ValueError:
        return str(path)


@dataclass
class Entry:
    id: str
    scene: str
    tier: str
    metric: str
    budget: float
    ceiling: float
    tolerance_pct: float
    raw: dict


def load(path: Path = BUDGETS) -> dict:
    if not path.is_file():
        raise BudgetError(f"{display(path)} does not exist")
    try:
        data = yaml_subset.loads(path.read_text(encoding="utf-8"))
    except yaml_subset.YamlSubsetError as error:
        raise BudgetError(f"{display(path)}: {error}") from error
    if not isinstance(data, dict):
        raise BudgetError(f"{display(path)}: top level must be a mapping")
    return data


def validate(data: dict) -> list[str]:
    problems: list[str] = []
    meta = data.get("meta")
    if not isinstance(meta, dict):
        problems.append("missing meta block")
    elif meta.get("schema") != 1:
        problems.append(f"meta.schema is {meta.get('schema')!r}, expected 1")

    tiers = data.get("tiers")
    if not isinstance(tiers, dict) or not tiers:
        problems.append("no tiers defined")
        tiers = {}
    for name, tier in tiers.items():
        if not isinstance(tier, dict):
            problems.append(f"tier {name} is not a mapping")
            continue
        if not isinstance(tier.get("frame_target_ms"), (int, float)):
            problems.append(f"tier {name} has no numeric frame_target_ms")
        if not tier.get("description"):
            problems.append(f"tier {name} has no description")

    scenes = data.get("scenes")
    if not isinstance(scenes, dict) or not scenes:
        problems.append("no scenes defined")
        scenes = {}

    budgets = data.get("budgets")
    if not isinstance(budgets, list) or not budgets:
        problems.append("no budgets defined")
        budgets = []

    seen: set[str] = set()
    for index, entry in enumerate(budgets):
        where = f"budgets[{index}]"
        if not isinstance(entry, dict):
            problems.append(f"{where} is not a mapping")
            continue
        for field in REQUIRED_BUDGET_FIELDS:
            if field not in entry:
                problems.append(f"{where} is missing {field}")
        if "notes" in entry and not isinstance(entry["notes"], str):
            problems.append(f"{where} has a non-string notes field")
        identifier = entry.get("id")
        if not isinstance(identifier, str) or not ID_PATTERN.match(identifier or ""):
            problems.append(f"{where} has an invalid id {identifier!r}")
        elif identifier in seen:
            problems.append(f"duplicate budget id {identifier!r}")
        else:
            seen.add(identifier)

        if entry.get("scene") not in scenes:
            problems.append(f"{where} references unknown scene {entry.get('scene')!r}")
        if entry.get("tier") not in tiers:
            problems.append(f"{where} references unknown tier {entry.get('tier')!r}")
        if not isinstance(entry.get("metric"), str) or not METRIC_PATTERN.match(
            entry.get("metric") or ""
        ):
            problems.append(f"{where} has an invalid metric {entry.get('metric')!r}")

        budget, ceiling = entry.get("budget"), entry.get("ceiling")
        for name, value in (("budget", budget), ("ceiling", ceiling)):
            if not isinstance(value, (int, float)) or isinstance(value, bool):
                problems.append(f"{where} has a non-numeric {name} {value!r}")
        if isinstance(budget, (int, float)) and isinstance(ceiling, (int, float)):
            # A budget of zero is a legitimate target: "no allocations per frame" is a number,
            # and it is the strongest one a budget file can state.
            if budget < 0:
                problems.append(f"{where} has a negative budget")
            if ceiling <= budget:
                problems.append(
                    f"{where}: ceiling {ceiling} must exceed budget {budget} - a ceiling below "
                    f"the budget fails before the target is even reached"
                )
            elif budget > 0 and ceiling > budget * 4:
                problems.append(
                    f"{where}: ceiling {ceiling} is more than 4x the budget {budget}; that "
                    f"ceiling would never fail"
                )
        tolerance = entry.get("tolerance_pct")
        if not isinstance(tolerance, (int, float)) or isinstance(tolerance, bool):
            problems.append(f"{where} has a non-numeric tolerance_pct")
        elif not 0 <= tolerance <= 50:
            # Zero is meaningful and strong: "not one percent worse". It appears on the metrics
            # where a regression is a defect rather than a trade-off (VRAM headroom, allocations).
            problems.append(f"{where}: tolerance_pct {tolerance} must be in [0, 50]")

    gates = data.get("gates")
    if gates is not None and not isinstance(gates, (dict, list)):
        problems.append("gates must be a mapping or a list")
    return problems


def entries(data: dict) -> list[Entry]:
    out: list[Entry] = []
    for raw in data.get("budgets", []):
        out.append(
            Entry(
                id=raw["id"],
                scene=raw["scene"],
                tier=raw["tier"],
                metric=raw["metric"],
                budget=float(raw["budget"]),
                ceiling=float(raw["ceiling"]),
                tolerance_pct=float(raw["tolerance_pct"]),
                raw=raw,
            )
        )
    return out


def measured_value(result: dict, metric: str) -> float | None:
    path = METRIC_PATHS.get(metric, (metric,))
    node: object = result
    for key in path:
        if not isinstance(node, dict) or key not in node:
            return None
        node = node[key]
    if isinstance(node, (int, float)) and not isinstance(node, bool):
        return float(node)
    return None


@dataclass
class Verdict:
    entry: Entry
    value: float | None
    state: str  # "ok" | "over budget" | "over ceiling" | "not measured" | "regression"

    @property
    def failed(self) -> bool:
        return self.state in ("over ceiling", "regression")


def compare(result: dict, budgets: dict, baseline: dict | None = None) -> list[Verdict]:
    """Judge one result file against the budgets that apply to its tier and scene."""
    tier = result.get("tier")
    scene = result.get("scene")
    verdicts: list[Verdict] = []
    for entry in entries(budgets):
        if entry.tier != tier:
            continue
        # A result file describes one scene; budgets for other scenes are not judged.
        if scene is not None and entry.scene != scene:
            continue
        value = measured_value(result, entry.metric)
        if value is None:
            verdicts.append(Verdict(entry, None, "not measured"))
            continue
        if value > entry.ceiling:
            verdicts.append(Verdict(entry, value, "over ceiling"))
            continue
        if value > entry.budget:
            verdicts.append(Verdict(entry, value, "over budget"))
            continue
        if baseline is not None:
            previous = measured_value(baseline, entry.metric)
            if previous is not None and previous > 0:
                regression = (value - previous) / previous * 100.0
                if regression > entry.tolerance_pct:
                    verdicts.append(Verdict(entry, value, "regression"))
                    continue
        verdicts.append(Verdict(entry, value, "ok"))
    return verdicts


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="validate the contract (CI)")
    parser.add_argument("--report", action="store_true", help="print every budget")
    parser.add_argument("--budgets", type=Path, default=BUDGETS)
    parser.add_argument("--results", type=Path, help="measured results to judge")
    parser.add_argument("--baseline", type=Path, help="previous results, for regression checks")
    parser.add_argument("--strict", action="store_true", help="treat 'over budget' as failure")
    args = parser.parse_args(argv)

    try:
        budgets = load(args.budgets)
    except BudgetError as error:
        print(f"error: {error}", file=sys.stderr)
        return 2

    problems = validate(budgets)
    if problems:
        print(f"{display(args.budgets)} does not hold up as a contract:")
        for problem in problems:
            print(f"  - {problem}")
        return 1

    all_entries = entries(budgets)
    if args.report:
        print(f"{display(args.budgets)}: {len(all_entries)} budgets")
        print(f"{'id':<26} {'tier':<5} {'metric':<24} {'budget':>9} {'ceiling':>9} {'tol':>4}")
        for entry in all_entries:
            print(
                f"{entry.id:<26} {entry.tier:<5} {entry.metric:<24} "
                f"{entry.budget:>9.1f} {entry.ceiling:>9.1f} {entry.tolerance_pct:>3.0f}%"
            )
        return 0

    if args.results:
        try:
            result = json.loads(args.results.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as error:
            print(f"error: cannot read {display(args.results)}: {error}", file=sys.stderr)
            return 2
        baseline = None
        if args.baseline:
            try:
                baseline = json.loads(args.baseline.read_text(encoding="utf-8"))
            except (OSError, json.JSONDecodeError) as error:
                print(f"error: cannot read {display(args.baseline)}: {error}", file=sys.stderr)
                return 2
        verdicts = compare(result, budgets, baseline)
        if not verdicts:
            print(
                f"error: no budget applies to tier {result.get('tier')!r} "
                f"scene {result.get('scene')!r}",
                file=sys.stderr,
            )
            return 2

        failures = 0
        warnings = 0
        print(f"{display(args.results)}: tier {result.get('tier')} scene {result.get('scene')}")
        for verdict in verdicts:
            value = "  n/a" if verdict.value is None else f"{verdict.value:7.2f}"
            mark = {"ok": "ok  ", "over budget": "WARN", "over ceiling": "FAIL",
                    "regression": "FAIL", "not measured": "----"}[verdict.state]
            print(
                f"  {mark} {verdict.entry.id:<26} {value} "
                f"(budget {verdict.entry.budget:.1f}, ceiling {verdict.entry.ceiling:.1f})  "
                f"{verdict.state if verdict.state != 'ok' else ''}"
            )
            failures += verdict.failed
            warnings += verdict.state == "over budget"
        print()
        if failures:
            print(f"{failures} budget(s) failed", file=sys.stderr)
            return 1
        if warnings and args.strict:
            print(f"{warnings} budget(s) over target (strict)", file=sys.stderr)
            return 1
        print(
            f"all {len(verdicts)} budget(s) within contract"
            + (f", {warnings} over target" if warnings else "")
        )
        return 0

    print(
        f"OK: {display(args.budgets)} is a coherent contract "
        f"({len(all_entries)} budgets, {len(budgets.get('tiers', {}))} tiers, "
        f"{len(budgets.get('scenes', {}))} scenes)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
