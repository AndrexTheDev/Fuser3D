#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Map design tokens onto real bTheme fields and emit the assignment table.

Input:  branding/theme/tokens.json        (design truth)
        branding/theme/btheme-map.json    (curated token -> field map)
        sdna/btheme-5.2.json              (fields parsed from the pinned upstream header)
Output: include/sculper/btheme_assignments.h  (path + RGBA bytes, what M1 writes into bTheme)

The point of the tool is not the file it writes - M1 can write that by hand - it is the
check: every mapped field must exist in the field inventory, every token must exist in the
token file, and no field may be mapped twice. A theme that references a field Blender does
not have loads without error and colours nothing, which looks like progress and is not.

Usage:
  python tools/theme/map_btheme.py             # write the header
  python tools/theme/map_btheme.py --check      # CI gate: header == generator, map valid
  python tools/theme/map_btheme.py --report     # coverage per struct + unmapped examples
Exit: 0 ok, 1 problems, 2 usage error.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

import btheme_spec as spec_mod

ROOT = spec_mod.ROOT
TOKENS = ROOT / "branding" / "theme" / "tokens.json"
MAP = ROOT / "branding" / "theme" / "btheme-map.json"
OUTPUT = ROOT / "include" / "sculper" / "btheme_assignments.h"

RGBA_RE = re.compile(
    r"rgba?\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*(?:,\s*([0-9.]+)\s*)?\)", re.I
)
HEX_RE = re.compile(r"^#([0-9a-f]{6})([0-9a-f]{2})?$", re.I)


class MapError(RuntimeError):
    pass


def flatten_colours(node: dict, prefix: str = "") -> dict[str, str]:
    """Flatten the token colour tree into "bg.panel" -> "#111715"."""
    out: dict[str, str] = {}
    for key, value in node.items():
        if isinstance(value, dict):
            out.update(flatten_colours(value, f"{prefix}{key}."))
        else:
            out[f"{prefix}{key}"] = str(value)
    return out


def parse_colour(value: str) -> tuple[int, int, int, int]:
    value = value.strip()
    rgba = RGBA_RE.match(value)
    if rgba:
        r, g, b = (int(rgba.group(i)) for i in (1, 2, 3))
        alpha = float(rgba.group(4)) if rgba.group(4) is not None else 1.0
        return (r, g, b, round(alpha * 255))
    hexed = HEX_RE.match(value)
    if hexed:
        raw = hexed.group(1)
        alpha = int(hexed.group(2), 16) if hexed.group(2) else 255
        return (
            int(raw[0:2], 16),
            int(raw[2:4], 16),
            int(raw[4:6], 16),
            alpha,
        )
    raise MapError(f"cannot parse colour {value!r}")


def load_inputs(root: Path = ROOT) -> tuple[dict[str, str], dict, spec_mod.Spec]:
    tokens_path = root / TOKENS.relative_to(ROOT)
    map_path = root / MAP.relative_to(ROOT)
    spec_path = root / spec_mod.DEFAULT_OUTPUT.relative_to(ROOT)
    for path in (tokens_path, map_path, spec_path):
        if not path.is_file():
            raise MapError(f"missing input: {path}")

    tokens = flatten_colours(json.loads(tokens_path.read_text(encoding="utf-8"))["color"])
    mapping = json.loads(map_path.read_text(encoding="utf-8"))
    field_spec = spec_mod.load(spec_path)
    return tokens, mapping, field_spec


def validate(tokens: dict[str, str], mapping: dict, field_spec: spec_mod.Spec) -> list[str]:
    problems: list[str] = []
    colors = field_spec.color_paths()

    seen: dict[str, str] = {}
    for entry in mapping.get("entries", []):
        path, token = entry.get("path"), entry.get("token")
        if not path or not token:
            problems.append(f"incomplete entry: {entry!r}")
            continue
        if path not in colors:
            hint = ""
            if path in field_spec.leaves():
                hint = " (field exists but is not an RGBA colour)"
            problems.append(f"unknown bTheme field: {path}{hint}")
        if token not in tokens:
            problems.append(f"unknown token: {token} (for {path})")
        if path in seen:
            problems.append(f"field mapped twice: {path} ({seen[path]} and {token})")
        seen[path] = token
        if token in tokens:
            try:
                parse_colour(tokens[token])
            except MapError as exc:
                problems.append(f"{token}: {exc}")

    for path in mapping.get("required", []):
        if path not in seen:
            problems.append(f"required field not mapped: {path}")

    return problems


def assignments(tokens: dict[str, str], mapping: dict) -> list[tuple[str, tuple[int, int, int, int]]]:
    out = []
    for entry in mapping.get("entries", []):
        out.append((entry["path"], parse_colour(tokens[entry["token"]])))
    return sorted(out, key=lambda item: item[0])


def render_header(tokens: dict[str, str], mapping: dict) -> str:
    rows = assignments(tokens, mapping)
    name = mapping.get("theme_name", "Sculper")
    lines = [
        "// SPDX-FileCopyrightText: 2026 the Sculper contributors",
        "// SPDX-License-Identifier: GPL-3.0-or-later",
        "//",
        "// GENERATED FILE - do not edit.",
        "// Source:   branding/theme/tokens.json + branding/theme/btheme-map.json",
        "// Fields:   sdna/btheme-5.2.json (parsed from the pinned upstream header)",
        "// Generator: tools/theme/map_btheme.py --check is a CI gate.",
        "",
        "#pragma once",
        "",
        "#include <array>",
        "#include <cstdint>",
        "",
        "namespace sculper::theme {",
        "",
        "struct BThemeAssignment {",
        "  const char* path;  // bTheme field path, e.g. \"space_view3d.wire\"",
        "  std::uint8_t r, g, b, a;",
        "};",
        "",
        f"inline constexpr std::array<BThemeAssignment, {len(rows)}> kBThemeAssignments{{{{",
    ]
    for path, (r, g, b, a) in rows:
        lines.append(f'    {{"{path}", {r}, {g}, {b}, {a}}},')
    lines += [
        "}};",
        "",
        f'inline constexpr const char* kThemeName = "{name}";',
        "",
        "}  // namespace sculper::theme",
        "",
    ]
    return "\n".join(lines)


def report(tokens: dict[str, str], mapping: dict, field_spec: spec_mod.Spec) -> str:
    colors = field_spec.color_paths()
    mapped = {entry["path"] for entry in mapping.get("entries", [])}
    lines = ["bTheme coverage", "----------------"]
    lines.append(f"theme:            {mapping.get('theme_name')}")
    lines.append(f"fields available: {len(colors)}")
    lines.append(f"fields mapped:    {len(mapped)} ({len(mapped) / max(1, len(colors)):.1%})")
    lines.append("")
    lines.append(f"{'struct':<24}{'mapped':>8}{'available':>12}{'coverage':>10}")
    groups: dict[str, tuple[int, int]] = {}
    for path in colors:
        group = path.split(".")[0]
        total, used = groups.get(group, (0, 0))
        groups[group] = (total + 1, used + (1 if path in mapped else 0))
    for group in sorted(groups):
        total, used = groups[group]
        lines.append(f"{group:<24}{used:>8}{total:>12}{used / total:>9.0%}")
    unmapped = sorted(set(colors) - mapped)
    lines.append("")
    lines.append("Unmapped fields inherit upstream defaults; first ten by name:")
    for path in unmapped[:10]:
        lines.append(f"  {path}")
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="map_btheme", description=__doc__.splitlines()[0])
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--report", action="store_true")
    args = parser.parse_args(argv)

    root = args.root
    try:
        tokens, mapping, field_spec = load_inputs(root)
    except MapError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    problems = validate(tokens, mapping, field_spec)
    if problems:
        for problem in problems:
            print(f"error: {problem}", file=sys.stderr)
        print(f"\n{len(problems)} mapping problem(s)", file=sys.stderr)
        return 1

    rendered = render_header(tokens, mapping)
    output = root / OUTPUT.relative_to(ROOT)

    if args.report:
        print(report(tokens, mapping, field_spec))
        return 0

    if args.check:
        if not output.is_file():
            print(f"missing: {output} (run map_btheme.py)", file=sys.stderr)
            return 1
        if output.read_text(encoding="utf-8") != rendered:
            print(f"stale: {output} (run map_btheme.py)", file=sys.stderr)
            return 1
        print(
            f"btheme assignments up to date ({len(mapping['entries'])} fields, "
            f"{len(mapping.get('required', []))} required)"
        )
        return 0

    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(rendered, encoding="utf-8")
    print(f"wrote {output} ({len(mapping['entries'])} assignments)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
