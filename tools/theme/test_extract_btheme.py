# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the bTheme extractor.

The synthetic header in TEST_HEADER mirrors every syntax the real upstream header uses
(nested structs, multi-variable lines, wrapped declarations, padding, pointers, arrays of
structs). If upstream adds a syntax, a test fails here instead of a field vanishing
silently from the inventory.
"""

from __future__ import annotations

import hashlib
import json
import tempfile
import unittest
from pathlib import Path
from typing import ClassVar

import btheme_spec as spec_mod

TEST_HEADER = """
/* A comment that must not confuse the parser */
typedef struct WidgetColors {
  unsigned char outline[4];
  unsigned char inner[4], inner_sel[4];
  unsigned char text[4], text_sel[4];
  char shaded;
  float roundness;
} WidgetColors;

typedef struct Space {
  unsigned char back[4];
  unsigned char text[4],
                text_hi[4];
  float grid_axis_brightness;
  char _pad0[3];
  struct Space *next, *prev;
} Space;

typedef struct bTheme {
  struct bTheme *next, *prev;
  char name[64];
  WidgetColors wcol_regular, wcol_tool;
  Space space_view3d;
  WidgetColors tarm[20];
  int active_theme_area;
} bTheme;
"""


class ParserTest(unittest.TestCase):
    def setUp(self) -> None:
        self.spec = spec_mod.parse(TEST_HEADER)

    def test_structs_and_order(self) -> None:
        self.assertEqual(self.spec.order, ["WidgetColors", "Space", "bTheme"])
        self.assertEqual(self.spec.root, "bTheme")

    def test_multi_variable_and_wrapped_declarations(self) -> None:
        widget = {e.name: e for e in self.spec.structs["WidgetColors"]}
        self.assertEqual(set(widget), {"outline", "inner", "inner_sel", "text", "text_sel",
                                       "shaded", "roundness"})
        space = {e.name: e for e in self.spec.structs["Space"]}
        self.assertIn("text_hi", space, "wrapped declaration must be joined, not dropped")

    def test_kinds(self) -> None:
        space = {e.name: e for e in self.spec.structs["Space"]}
        self.assertEqual(space["back"].kind, "color")
        self.assertEqual(space["grid_axis_brightness"].kind, "float")
        self.assertEqual(space["_pad0"].kind, "padding")
        self.assertEqual(space["next"].kind, "pointer")
        theme = {e.name: e for e in self.spec.structs["bTheme"]}
        self.assertEqual(theme["name"].kind, "string")
        self.assertEqual(theme["wcol_regular"].kind, "struct")
        self.assertEqual(theme["active_theme_area"].kind, "int")

    def test_leaves_are_flattened_with_paths(self) -> None:
        leaves = self.spec.leaves()
        self.assertIn("wcol_regular.outline", leaves)
        self.assertIn("space_view3d.text_hi", leaves)
        self.assertIn("tarm[].inner_sel", leaves)
        self.assertNotIn("_pad0", leaves)
        self.assertNotIn("next", leaves)

    def test_colour_paths_only_colours(self) -> None:
        colors = self.spec.color_paths()
        self.assertIn("space_view3d.back", colors)
        self.assertNotIn("space_view3d.grid_axis_brightness", colors)
        self.assertTrue(all(entry.kind == "color" for entry in colors.values()))

    def test_array_of_structs_is_not_exploded(self) -> None:
        colors = self.spec.color_paths()
        tarm = [path for path in colors if path.startswith("tarm[]")]
        # WidgetColors has five colour fields; 20 elements must not produce 100 paths.
        self.assertEqual(len(tarm), 5, "one path per distinct field, not per element")

    def test_comments_are_ignored(self) -> None:
        self.assertNotIn("A comment", json.dumps(spec_mod.to_json(self.spec, {})))


class RefusalTest(unittest.TestCase):
    """Anything the parser does not understand must raise, never be skipped."""

    def test_unknown_type(self) -> None:
        with self.assertRaises(spec_mod.ParseError):
            spec_mod.parse("typedef struct bTheme { SomeWeirdType field; } bTheme;")

    def test_unsupported_array_size(self) -> None:
        with self.assertRaises(spec_mod.ParseError):
            spec_mod.parse("typedef struct bTheme { char buf[MAX_NAME]; } bTheme;")

    def test_missing_root(self) -> None:
        with self.assertRaises(spec_mod.ParseError):
            spec_mod.parse("typedef struct Other { int a; } Other;")

    def test_unterminated_declaration(self) -> None:
        with self.assertRaises(spec_mod.ParseError):
            spec_mod.parse("typedef struct bTheme { int a } bTheme;")

    def test_unknown_nested_struct(self) -> None:
        # The type is not declared anywhere in the file: refuse at parse time rather than
        # inventing a leaf that the renderer would never read.
        with self.assertRaises(spec_mod.ParseError):
            spec_mod.parse("typedef struct bTheme { Unknown inner; } bTheme;")


class RealHeaderTest(unittest.TestCase):
    """The vendored upstream header must yield the inventory we ship."""

    source: ClassVar[Path]
    spec: ClassVar[spec_mod.Spec]

    @classmethod
    def setUpClass(cls) -> None:
        cls.source = spec_mod.DEFAULT_SOURCE
        if not cls.source.is_file():
            raise unittest.SkipTest("vendored header missing")
        cls.spec = spec_mod.parse(cls.source.read_text(encoding="utf-8"))

    def test_header_is_pinned_in_the_manifest(self) -> None:
        manifest = json.loads(spec_mod.MANIFEST.read_text(encoding="utf-8"))
        entry = next(f for f in manifest["files"] if f["path"].endswith("DNA_theme_types.h"))
        digest = hashlib.sha256(self.source.read_bytes()).hexdigest()
        self.assertEqual(digest, entry["sha256"], "vendored header drifted from its pin")
        self.assertEqual(self.source.stat().st_size, entry["bytes"])
        self.assertRegex(entry["commit"], r"^[0-9a-f]{40}$")

    def test_expected_structure(self) -> None:
        self.assertEqual(len(self.spec.structs), 19)
        theme = {e.name for e in self.spec.structs["bTheme"]}
        for expected in (
            "tui", "regions", "common", "space_view3d", "space_properties", "space_node",
            "space_sequencer", "tarm", "collection_color", "strip_color",
        ):
            self.assertIn(expected, theme)

    def test_inventory_is_large_and_colour_heavy(self) -> None:
        leaves = self.spec.leaves()
        colors = self.spec.color_paths()
        self.assertGreater(len(leaves), 3000)
        self.assertGreater(len(colors), 3000)
        # Every editor that can be themed must expose its own space struct.
        spaces = {path.split(".")[0] for path in colors if path.startswith("space_")}
        self.assertGreaterEqual(len(spaces), 15)

    def test_generated_json_matches_parser(self) -> None:
        output = spec_mod.DEFAULT_OUTPUT
        if not output.is_file():
            self.skipTest("generated spec missing")
        payload = json.loads(output.read_text(encoding="utf-8"))
        self.assertEqual(payload["upstream"]["sha256"],
                         hashlib.sha256(self.source.read_bytes()).hexdigest())
        regenerated = spec_mod.to_json(self.spec, spec_mod.upstream_metadata(self.source))
        self.assertEqual(payload, json.loads(json.dumps(regenerated)))


class CliTest(unittest.TestCase):
    def test_check_detects_stale_output(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            root = Path(tmpdir)
            (root / "sdna" / "upstream").mkdir(parents=True)
            (root / "sdna" / "upstream" / "DNA_theme_types.h").write_text(TEST_HEADER)
            (root / "sdna" / "upstream" / "manifest.json").write_text('{"files": []}')

            import extract_btheme

            self.assertEqual(extract_btheme.main(["--root", str(root)]), 0)
            self.assertEqual(extract_btheme.main(["--root", str(root), "--check"]), 0)
            (root / "sdna" / "btheme-5.2.json").write_text("{}")
            self.assertEqual(extract_btheme.main(["--root", str(root), "--check"]), 1)
            self.assertEqual(extract_btheme.main(["--root", str(root), "--report"]), 0)


if __name__ == "__main__":
    unittest.main()
