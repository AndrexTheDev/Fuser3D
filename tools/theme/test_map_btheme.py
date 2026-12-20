# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the token -> bTheme mapper.

The mapper's job is to fail loudly on the mistakes that produce a theme which loads and
does nothing: a field name that Blender does not have, a token that does not exist, a field
mapped twice, a required field quietly dropped.
"""

from __future__ import annotations

import json
import tempfile
import unittest
from pathlib import Path

import btheme_spec as spec_mod
import map_btheme as mb

MINI_HEADER = """
typedef struct WidgetColors {
  unsigned char outline[4];
  unsigned char inner[4], inner_sel[4];
  unsigned char text[4], text_sel[4];
  short shadetop;
} WidgetColors;

typedef struct Space {
  unsigned char back[4];
  unsigned char text[4];
  unsigned char grid[4];
  float grid_axis_brightness;
} Space;

typedef struct ThemeUI {
  WidgetColors wcol_regular;
  unsigned char panel_back[4];
} ThemeUI;

typedef struct bTheme {
  char name[64];
  ThemeUI tui;
  Space space_view3d;
} bTheme;
"""

TOKENS = {
    "color": {
        "bg": {"base": "#0B0F0E", "panel": "#111715"},
        "accent": {"green": "#8FE04C", "yellow": "#FFD447"},
        "viewport": {"overlay-scrim": "rgba(11, 15, 14, 0.80)"},
    }
}


class ColourParsingTest(unittest.TestCase):
    def test_hex_six(self) -> None:
        self.assertEqual(mb.parse_colour("#8FE04C"), (0x8F, 0xE0, 0x4C, 255))

    def test_hex_eight(self) -> None:
        self.assertEqual(mb.parse_colour("#8FE04C80"), (0x8F, 0xE0, 0x4C, 0x80))

    def test_rgba(self) -> None:
        self.assertEqual(mb.parse_colour("rgba(11, 15, 14, 0.80)"), (11, 15, 14, 204))

    def test_rgb_without_alpha(self) -> None:
        self.assertEqual(mb.parse_colour("rgb(1, 2, 3)"), (1, 2, 3, 255))

    def test_garbage_is_refused(self) -> None:
        with self.assertRaises(mb.MapError):
            mb.parse_colour("chartreuse-ish")


class FlattenTest(unittest.TestCase):
    def test_nested_tree(self) -> None:
        flat = mb.flatten_colours(TOKENS["color"])
        self.assertEqual(flat["bg.panel"], "#111715")
        self.assertEqual(flat["viewport.overlay-scrim"], "rgba(11, 15, 14, 0.80)")


class Fixture:
    """A temporary repository with a tiny theme spec."""

    def __init__(self, tmp: Path, entries: list[dict], required: list[str] | None = None) -> None:
        self.root = tmp
        spec = spec_mod.parse(MINI_HEADER)
        payload = spec_mod.to_json(spec, {"tag": "test"})
        (tmp / "sdna").mkdir(parents=True)
        (tmp / "sdna" / "btheme-5.2.json").write_text(json.dumps(payload))
        (tmp / "branding" / "theme").mkdir(parents=True)
        (tmp / "branding" / "theme" / "tokens.json").write_text(json.dumps(TOKENS))
        self.mapping = {
            "schema": 1,
            "theme_name": "Sculper Dark",
            "required": required or [],
            "entries": entries,
        }
        self.write_mapping()

    def write_mapping(self) -> None:
        (self.root / "branding" / "theme" / "btheme-map.json").write_text(json.dumps(self.mapping))

    def problems(self) -> list[str]:
        tokens, mapping, field_spec = mb.load_inputs(self.root)
        return mb.validate(tokens, mapping, field_spec)


GOOD_ENTRIES = [
    {"path": "space_view3d.back", "token": "bg.base"},
    {"path": "space_view3d.text", "token": "accent.green"},
    {"path": "tui.wcol_regular.inner", "token": "bg.panel"},
]


class ValidateTest(unittest.TestCase):
    def test_clean_mapping_passes(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            fixture = Fixture(Path(tmpdir), GOOD_ENTRIES, required=["space_view3d.back"])
            self.assertEqual(fixture.problems(), [])

    def test_unknown_field_is_reported(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            entries = GOOD_ENTRIES + [{"path": "space_view3d.not_a_field", "token": "bg.base"}]
            fixture = Fixture(Path(tmpdir), entries)
            problems = fixture.problems()
            self.assertTrue(any("unknown bTheme field" in p for p in problems), problems)

    def test_non_colour_field_is_reported_with_a_hint(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            entries = [{"path": "space_view3d.grid_axis_brightness", "token": "bg.base"}]
            fixture = Fixture(Path(tmpdir), entries)
            problems = fixture.problems()
            self.assertTrue(any("not an RGBA colour" in p for p in problems), problems)

    def test_unknown_token_is_reported(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            entries = [{"path": "space_view3d.back", "token": "bg.nonexistent"}]
            fixture = Fixture(Path(tmpdir), entries)
            problems = fixture.problems()
            self.assertTrue(any("unknown token" in p for p in problems), problems)

    def test_duplicate_field_is_reported(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            entries = GOOD_ENTRIES + [{"path": "space_view3d.back", "token": "accent.yellow"}]
            fixture = Fixture(Path(tmpdir), entries)
            problems = fixture.problems()
            self.assertTrue(any("mapped twice" in p for p in problems), problems)

    def test_missing_required_field_is_reported(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            fixture = Fixture(Path(tmpdir), GOOD_ENTRIES, required=["space_view3d.grid"])
            problems = fixture.problems()
            self.assertTrue(any("required field not mapped" in p for p in problems), problems)

    def test_incomplete_entry_is_reported(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            fixture = Fixture(Path(tmpdir), [{"path": "space_view3d.back"}])
            problems = fixture.problems()
            self.assertTrue(any("incomplete entry" in p for p in problems), problems)

    def test_missing_inputs_are_reported(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            with self.assertRaises(mb.MapError):
                mb.load_inputs(Path(tmpdir))


class EmitTest(unittest.TestCase):
    def test_header_is_sorted_and_counted(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            Fixture(Path(tmpdir), GOOD_ENTRIES)  # writes the inputs the loader reads
            tokens, mapping, _ = mb.load_inputs(Path(tmpdir))
            header = mb.render_header(tokens, mapping)
            rows = [line for line in header.splitlines() if line.strip().startswith('{"')]
            self.assertEqual(len(rows), len(GOOD_ENTRIES))
            paths = [line.split('"')[1] for line in rows]
            self.assertEqual(paths, sorted(paths))
            self.assertIn("std::array<BThemeAssignment, 3>", header)
            self.assertIn("Sculper Dark", header)
            self.assertIn("SPDX-License-Identifier: GPL-3.0-or-later", header)
            self.assertIn("#pragma once", header)

    def test_rgba_token_is_emitted_with_alpha(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            entries = [{"path": "space_view3d.back", "token": "viewport.overlay-scrim"}]
            Fixture(Path(tmpdir), entries)  # writes the inputs the loader reads
            tokens, mapping, _ = mb.load_inputs(Path(tmpdir))
            header = mb.render_header(tokens, mapping)
            self.assertIn('{"space_view3d.back", 11, 15, 14, 204}', header)

    def test_output_is_deterministic(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            Fixture(Path(tmpdir), GOOD_ENTRIES)
            tokens, mapping, _ = mb.load_inputs(Path(tmpdir))
            self.assertEqual(mb.render_header(tokens, mapping), mb.render_header(tokens, mapping))

    def test_report_mentions_coverage(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            Fixture(Path(tmpdir), GOOD_ENTRIES)
            tokens, mapping, field_spec = mb.load_inputs(Path(tmpdir))
            text = mb.report(tokens, mapping, field_spec)
            self.assertIn("fields available", text)
            self.assertIn("coverage", text)
            self.assertIn("space_view3d", text)


class CliTest(unittest.TestCase):
    def test_check_and_write_cycle(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(tmpdir)
            Fixture(root, GOOD_ENTRIES)
            (root / "include" / "sculper").mkdir(parents=True)
            self.assertEqual(mb.main(["--root", str(root)]), 0)
            self.assertEqual(mb.main(["--root", str(root), "--check"]), 0)
            target = root / "include" / "sculper" / "btheme_assignments.h"
            target.write_text("// stale\n")
            self.assertEqual(mb.main(["--root", str(root), "--check"]), 1)
            self.assertEqual(mb.main(["--root", str(root), "--report"]), 0)

    def test_invalid_mapping_exits_one(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(tmpdir)
            fixture = Fixture(root, [{"path": "nope.nope", "token": "bg.base"}])
            self.assertEqual(mb.main(["--root", str(fixture.root)]), 1)


if __name__ == "__main__":
    unittest.main()
