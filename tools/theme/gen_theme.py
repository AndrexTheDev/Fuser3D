#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate theme artifacts from branding/theme/tokens.json.

Single source of truth -> two consumers:

    include/sculper/theme_tokens.h        C++ constants for the Sculper shell
    branding/theme/dist/sculper-theme.json  runtime theme document (roles resolved)

Design rules enforced here (and tested in test_gen_theme.py):

* No literal colours in code: every colour comes from a token.
* Every colour token must be used by at least one semantic role -- a token nobody
  consumes is either dead weight or a missing mapping, both are bugs.
* Every role maps to an existing token (typos fail the build).
* `--check` regenerates in memory and compares with the committed files, so the
  artifacts can never silently drift from the tokens (CI gate).

Not generated here: Blender's `bTheme` XML. Its field names must be captured from the
reference 5.2 LTS build first (export a theme, diff the field names). Writing that XML
from guesswork would produce a file that looks right and does nothing. See
tools/theme/README.md for the exact procedure.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from dataclasses import dataclass
from pathlib import Path
from typing import Any

DEFAULT_TOKENS = Path("branding/theme/tokens.json")
DEFAULT_HEADER = Path("include/sculper/theme_tokens.h")
DEFAULT_JSON = Path("branding/theme/dist/sculper-theme.json")
DEFAULT_BRAND = Path("brand/brand.json")

HEX_RE = re.compile(r"^#([0-9a-fA-F]{6})$")
RGBA_RE = re.compile(r"^rgba?\(\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*(?:,\s*([0-9.]+)\s*)?\)$")


class ThemeError(Exception):
    """Invalid token document or mapping."""


# --------------------------------------------------------------------------- #
# Colour handling
# --------------------------------------------------------------------------- #

@dataclass(frozen=True)
class Rgba:
    r: float
    g: float
    b: float
    a: float = 1.0

    @classmethod
    def parse(cls, value: str) -> "Rgba":
        value = value.strip()
        if match := HEX_RE.match(value):
            hex_digits = match.group(1)
            return cls(
                int(hex_digits[0:2], 16) / 255.0,
                int(hex_digits[2:4], 16) / 255.0,
                int(hex_digits[4:6], 16) / 255.0,
                1.0,
            )
        if match := RGBA_RE.match(value):
            r, g, b = (int(match.group(i)) for i in (1, 2, 3))
            a = float(match.group(4)) if match.group(4) is not None else 1.0
            if not all(0 <= c <= 255 for c in (r, g, b)) or not (0.0 <= a <= 1.0):
                raise ThemeError(f"colour component out of range: {value!r}")
            return cls(r / 255.0, g / 255.0, b / 255.0, a)
        raise ThemeError(f"unsupported colour format: {value!r}")

    def hex8(self) -> str:
        """#RRGGBBAA."""
        return "#{:02X}{:02X}{:02X}{:02X}".format(
            round(self.r * 255), round(self.g * 255), round(self.b * 255), round(self.a * 255)
        )

    def cpp(self) -> str:
        return f"{{{self.r:.6f}f, {self.g:.6f}f, {self.b:.6f}f, {self.a:.6f}f}}"


# --------------------------------------------------------------------------- #
# Semantic role map: the single place where design intent becomes code
# --------------------------------------------------------------------------- #

ROLE_MAP: dict[str, str] = {
    # surfaces
    "window.background": "color.bg.base",
    "panel.background": "color.bg.panel",
    "panel.border": "color.border.subtle",
    "panel.resize_handle": "color.border.strong",
    "popup.background": "color.bg.elevated",
    "popup.border": "color.border.default",
    # controls
    "control.background": "color.bg.active",
    "control.hover": "color.bg.hover",
    "control.press": "color.bg.active",
    "control.border": "color.border.default",
    "control.focus_ring": "color.accent.green",
    # text
    "text.primary": "color.text.primary",
    "text.secondary": "color.text.secondary",
    "text.tertiary": "color.text.tertiary",
    "text.disabled": "color.text.disabled",
    "text.on_accent": "color.text.on-accent",
    # buttons
    "button.primary.background": "color.accent.green",
    "button.primary.hover": "color.accent.green-hover",
    "button.primary.press": "color.accent.green-press",
    "button.primary.label": "color.text.on-accent",
    "button.secondary.background": "color.bg.active",
    "button.secondary.label": "color.text.primary",
    "button.danger.label": "color.accent.red",
    # tabs
    "tab.active.label": "color.text.primary",
    "tab.active.underline": "color.accent.green",
    "tab.inactive.label": "color.text.secondary",
    "tab.inactive.underline": "color.accent.green-dim",
    # data / feedback
    "selection.fill": "color.accent.green-dim",
    "selection.outline": "color.accent.green",
    "numeric.drag_indicator": "color.accent.yellow",
    "keyframe.marker": "color.accent.yellow",
    "modified.marker": "color.accent.yellow",
    "progress.fill": "color.accent.green",
    "progress.track": "color.bg.active",
    "status.info": "color.accent.teal",
    "status.success": "color.accent.green",
    "status.warning": "color.accent.amber",
    "status.error": "color.accent.red",
    # viewport
    "viewport.background": "color.bg.base",
    "viewport.grid_minor": "color.viewport.grid-minor",
    "viewport.grid_major": "color.viewport.grid-major",
    "viewport.wire": "color.viewport.wire",
    "viewport.axis_x": "color.viewport.axis-x",
    "viewport.axis_y": "color.viewport.axis-y",
    "viewport.axis_z": "color.viewport.axis-z",
    "viewport.selection": "color.viewport.selection",
    "viewport.active": "color.viewport.active",
    "viewport.cursor": "color.viewport.cursor",
    "viewport.overlay_scrim": "color.viewport.overlay-scrim",
    "panel.header.background": "color.bg.panel",
}


def flatten(node: Any, prefix: str = "") -> dict[str, Any]:
    out: dict[str, Any] = {}
    if isinstance(node, dict):
        for key, value in node.items():
            out.update(flatten(value, f"{prefix}.{key}" if prefix else key))
    else:
        out[prefix] = node
    return out


def lookup(flat: dict[str, Any], path: str) -> Any:
    if path not in flat:
        raise ThemeError(f"role token {path!r} does not exist (typo or renamed token)")
    return flat[path]


# --------------------------------------------------------------------------- #
# Emission
# --------------------------------------------------------------------------- #

CPP_IDENT_RE = re.compile(r"[^A-Za-z0-9]+")


def role_to_ident(role: str) -> str:
    parts = CPP_IDENT_RE.split(role)
    return "k" + "".join(p[:1].upper() + p[1:] for p in parts if p)


def build_header(tokens: dict, brand: dict, roles: dict[str, Rgba]) -> str:
    name = brand["identity"]["product_name"]
    meta = tokens.get("meta", {})
    version = meta.get("version", "0.0.0")

    lines: list[str] = []
    lines.append("// SPDX-FileCopyrightText: 2026 the Sculper contributors")
    lines.append("// SPDX-License-Identifier: GPL-3.0-or-later")
    lines.append("// GENERATED FILE - do not edit. Source: branding/theme/tokens.json")
    lines.append("// Generator: tools/theme/gen_theme.py --check is a CI gate.")
    lines.append("")
    lines.append("#pragma once")
    lines.append("")
    lines.append("#include <string_view>")
    lines.append("")
    lines.append("namespace sculper::theme {")
    lines.append("")
    lines.append("struct Color {")
    lines.append("  float r, g, b, a;")
    lines.append("};")
    lines.append("")
    lines.append(f'inline constexpr std::string_view kThemeName = "{meta.get("name", name)}";')
    lines.append(f'inline constexpr std::string_view kThemeVersion = "{version}";')
    lines.append(f'inline constexpr std::string_view kProductName = "{name}";')
    lines.append("")
    lines.append("// --- semantic roles (resolved tokens) ---------------------------------")
    for role in sorted(roles):
        colour = roles[role]
        ident = role_to_ident(role)
        lines.append(f"inline constexpr Color {ident}{colour.cpp()};")
    lines.append("")
    lines.append("// --- raw tokens -------------------------------------------------------")
    flat_colors = tokens_flat_colors(tokens)
    for path in sorted(flat_colors):
        ident = role_to_ident(path.replace("color.", "token_"))
        lines.append(f"inline constexpr Color {ident} = {Rgba.parse(flat_colors[path]).cpp()};")
    lines.append("")
    lines.append("// --- metrics ----------------------------------------------------------")
    for key, value in sorted(tokens.get("space", {}).items(), key=lambda kv: int(kv[0])):
        lines.append(f"inline constexpr int kSpace{key} = {int(value)};")
    for key, value in sorted(tokens.get("radius", {}).items()):
        lines.append(f"inline constexpr int kRadius{key.capitalize()} = {int(value)};")
    lines.append(f"inline constexpr int kBorderWidth = {int(tokens.get('border', {}).get('width', 1))};")
    lines.append(f"inline constexpr int kFocusRingWidth = {int(tokens.get('border', {}).get('focus-width', 2))};")
    for key, value in sorted(tokens.get("typography", {}).get("scale", {}).items()):
        lines.append(f"inline constexpr int kType{key.capitalize()}Size = {int(value['size'])};")
    for key, value in sorted(tokens.get("density", {}).items()):
        lines.append(f"inline constexpr int kDensity{key.capitalize()}Row = {int(value['row'])};")
    lines.append("")
    lines.append("}  // namespace sculper::theme")
    lines.append("")
    return "\n".join(lines)


def tokens_flat_colors(tokens: dict) -> dict[str, str]:
    flat = flatten(tokens.get("color", {}))
    return {f"color.{k}": v for k, v in flat.items() if isinstance(v, str)}


def build_json(tokens: dict, brand: dict, roles: dict[str, Rgba]) -> str:
    flat = tokens_flat_colors(tokens)
    used_tokens = set(ROLE_MAP.values())

    document = {
        "schema": 1,
        "generated_by": "tools/theme/gen_theme.py",
        "product": brand["identity"]["product_name"],
        "name": tokens.get("meta", {}).get("name", "Theme"),
        "version": tokens.get("meta", {}).get("version", "0.0.0"),
        "roles": {role: roles[role].hex8() for role in sorted(roles)},
        "token_sources": {role: ROLE_MAP[role] for role in sorted(ROLE_MAP)},
        "metrics": {
            "space": tokens.get("space", {}),
            "radius": tokens.get("radius", {}),
            "border": tokens.get("border", {}),
            "density": tokens.get("density", {}),
            "typography_scale": tokens.get("typography", {}).get("scale", {}),
        },
        "audit": {
            "colour_tokens": len(flat),
            "tokens_used": len(used_tokens),
            "tokens_unused": sorted(set(flat) - used_tokens),
            "roles": len(roles),
        },
    }
    return json.dumps(document, indent=2, sort_keys=False, ensure_ascii=False) + "\n"


def generate(tokens: dict, brand: dict) -> tuple[str, str]:
    flat = tokens_flat_colors(tokens)
    if not flat:
        raise ThemeError("token document contains no colours")

    roles: dict[str, Rgba] = {}
    for role, token_path in ROLE_MAP.items():
        roles[role] = Rgba.parse(str(lookup(flat, token_path)))

    unused = sorted(set(flat) - set(ROLE_MAP.values()))
    if unused:
        raise ThemeError(
            "colour token(s) not consumed by any semantic role: " + ", ".join(unused)
            + " - add a role in ROLE_MAP or delete the token"
        )

    return build_header(tokens, brand, roles), build_json(tokens, brand, roles)


# --------------------------------------------------------------------------- #
# CLI
# --------------------------------------------------------------------------- #

def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="gen_theme",
        description="Generate Sculper theme artifacts from design tokens.",
    )
    parser.add_argument("--tokens", type=Path, default=DEFAULT_TOKENS)
    parser.add_argument("--brand", type=Path, default=DEFAULT_BRAND)
    parser.add_argument("--out-header", type=Path, default=DEFAULT_HEADER)
    parser.add_argument("--out-json", type=Path, default=DEFAULT_JSON)
    parser.add_argument("--check", action="store_true",
                        help="fail if generated output differs from the committed files")
    parser.add_argument("--stdout", action="store_true", help="print instead of writing")
    args = parser.parse_args(argv)

    try:
        tokens = json.loads(args.tokens.read_text())
        brand = json.loads(args.brand.read_text())
        header, document = generate(tokens, brand)
    except (OSError, json.JSONDecodeError, ThemeError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    if args.stdout:
        print(header)
        print(document)
        return 0

    outputs = {args.out_header: header, args.out_json: document}

    if args.check:
        drifted = []
        for path, expected in outputs.items():
            if not path.exists():
                drifted.append(f"{path}: missing")
            elif path.read_text() != expected:
                drifted.append(f"{path}: differs from tokens")
        if drifted:
            print("theme artifacts are out of date:", file=sys.stderr)
            for item in drifted:
                print(f"  - {item}", file=sys.stderr)
            print("run: python tools/theme/gen_theme.py", file=sys.stderr)
            return 1
        print(f"theme artifacts up to date ({len(outputs)} files)")
        return 0

    for path, content in outputs.items():
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)
        print(f"wrote {path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
