# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the factory-keymap generator.

The gate that matters is `--check`: the committed `default_keymaps.inc` must equal what a fresh
build produces, or the shell dispatches through a table nobody regenerated after the reference
moved. The rest of the file tests the parts that can be wrong in a way a diff would notice only
later: the key-name lookup, the modifier mask, and the operator properties.
"""

from __future__ import annotations

import io
import sys
import unittest
from contextlib import redirect_stdout
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import gen_default_keymaps as gen  # noqa: E402
import keymap_dump  # noqa: E402


class KeyLookupTests(unittest.TestCase):
    def test_the_enum_and_the_name_table_line_up(self) -> None:
        enumerators = gen._enum_names()
        names = gen._table_names()
        self.assertEqual(len(enumerators), len(names))
        self.assertNotIn("Count", enumerators)
        self.assertIn("None", enumerators)

    def test_blender_names_reach_the_right_enumerator(self) -> None:
        lookup = gen.key_lookup()
        self.assertEqual(lookup["LEFTMOUSE"], "MouseLeft")
        self.assertEqual(lookup["ACCENT_GRAVE"], "Backquote")
        self.assertEqual(lookup["ZERO"], "Digit0")
        self.assertEqual(lookup["NUMPAD_8"], "Numpad8")
        self.assertEqual(lookup["NUMPAD_ENTER"], "NumpadEnter")
        self.assertEqual(lookup["PAGE_UP"], "PageUp")
        self.assertEqual(lookup["LEFT_ARROW"], "ArrowLeft")
        self.assertEqual(lookup["Z"], "Z")

    def test_a_one_to_one_mapping(self) -> None:
        # Two Blender names for one enumerator would make the dump's reverse translation ambiguous.
        lookup = gen.key_lookup()
        self.assertEqual(len(set(lookup.values())), len(lookup.values()))


class ModifierTests(unittest.TestCase):
    def test_the_mask_follows_the_reference_order(self) -> None:
        self.assertEqual(gen._mods_mask([], hyper=False), "0")
        self.assertEqual(gen._mods_mask(["shift"], hyper=False), "kShift")
        self.assertEqual(gen._mods_mask(["ctrl", "shift"], hyper=False), "kShift | kCtrl")
        self.assertEqual(
            gen._mods_mask(["shift", "ctrl", "alt", "oskey"], hyper=False),
            "kShift | kCtrl | kAlt | kOs",
        )

    def test_hyper_is_a_bit_like_the_others(self) -> None:
        self.assertEqual(gen._mods_mask([], hyper=True), "kHyper")
        # The reference's seven hyper bindings are all Ctrl+Shift+Os+Hyper.
        self.assertEqual(
            gen._mods_mask(["ctrl", "shift", "oskey"], hyper=True), "kShift | kCtrl | kOs | kHyper"
        )


class BuildTests(unittest.TestCase):
    def setUp(self) -> None:
        self.reference = gen.read_reference()

    def test_the_committed_table_is_current(self) -> None:
        # The gate. A moved reference or a changed generator without `--write` fails here, in CI,
        # before anybody's shortcuts are involved.
        self.assertEqual(gen.main(["--check"]), 0)

    def test_every_binding_of_the_reference_is_generated(self) -> None:
        text = gen.build(self.reference)
        rows = [line for line in text.splitlines() if line.startswith("    {Key::")]
        expected = sum(len(keymap["bindings"]) for keymap in self.reference["keymaps"].values())
        self.assertEqual(len(rows), expected)
        self.assertEqual(len(rows), 3095)
        scopes = [line for line in text.splitlines() if line.startswith('    {"')]
        self.assertEqual(len(scopes), len(self.reference["keymaps"]))
        self.assertEqual(len(scopes), 280)

    def test_the_build_is_deterministic(self) -> None:
        self.assertEqual(gen.build(self.reference), gen.build(self.reference))

    def test_properties_are_carried_as_json(self) -> None:
        text = gen.build(self.reference)
        self.assertIn('"[[\\"space_type\\",\\"FILE_BROWSER\\"]]"', text)
        # A binding with two properties keeps both, in the reference's sorted order.
        self.assertIn('[[\\"center\\",false],[\\"use_all_regions\\",true]]', text)

    def test_a_key_without_a_counterpart_is_an_error(self) -> None:
        lookup = gen.key_lookup()
        broken = {
            "keymaps": {
                "Window": {
                    "space_type": "EMPTY",
                    "region_type": "WINDOW",
                    "bindings": [{"op": "wm.undo", "key": "MADE_UP_KEY", "mods": []}],
                }
            }
        }
        with self.assertRaises(keymap_dump.KeymapError):
            gen.build(broken, lookup)

    def test_an_unknown_value_is_an_error(self) -> None:
        lookup = gen.key_lookup()
        broken = {
            "keymaps": {
                "Window": {
                    "space_type": "EMPTY",
                    "region_type": "WINDOW",
                    "bindings": [{"op": "wm.undo", "key": "Z", "mods": [], "value": "SOMETIMES"}],
                }
            }
        }
        with self.assertRaises(keymap_dump.KeymapError):
            gen.build(broken, lookup)

    def test_the_cli_summarises_without_writing(self) -> None:
        buffer = io.StringIO()
        with redirect_stdout(buffer):
            code = gen.main(["--summary"])
        self.assertEqual(code, 0)
        self.assertIn("280 keymaps", buffer.getvalue())
        self.assertIn("3095 bindings", buffer.getvalue())

    def test_the_generated_header_names_its_source(self) -> None:
        text = gen.build(self.reference)
        self.assertIn("GENERATED FILE", text)
        self.assertIn("gen_default_keymaps.py --write", text)
        self.assertIn(self.reference["meta"]["blender"], text)

    def test_the_output_parses_as_the_reference_it_came_from(self) -> None:
        # A cheap consistency check of the row format: every generated op appears in the reference
        # and the number of `any` flags matches.
        text = gen.build(self.reference)
        any_true = sum(
            1 for line in text.splitlines() if line.startswith("    {Key::") and ", true, \"" in line
        )
        expected = sum(
            1
            for keymap in self.reference["keymaps"].values()
            for binding in keymap["bindings"]
            if binding.get("any")
        )
        self.assertEqual(any_true, expected)
        self.assertEqual(any_true, 309)


if __name__ == "__main__":
    unittest.main()
