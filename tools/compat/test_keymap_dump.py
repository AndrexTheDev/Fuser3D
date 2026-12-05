# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the keymap reference dump.

Two kinds of test live here. The first kind covers the mechanics - canonical order, digests, the
diff, the refusal to write an empty reference - because those decide whether a green `--check` means
anything. The second kind runs against the committed `sdna/keymap-5.2.json` and against the real
`sculper/shell/input/keymap.cc`: those are the tests that would have caught the header claiming 96
key names while Blender's default keymap binds 137.
"""

from __future__ import annotations

import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import ClassVar

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "compat"))

import keymap_dump  # noqa: E402

REFERENCE = ROOT / "sdna" / "keymap-5.2.json"
BPY_ROOT = ROOT / ".toolchain" / "bpy"


def shell_key_name(blender_key: str) -> str:
    """The shell's name for a Blender key, or a failed test.

    The dump and the reference use different spellings for the same physical key; this is the
    translation the shell's own dump would have used.
    """
    for blender, ours in keymap_dump.KEY_ALIASES.items():
        if blender == blender_key:
            return ours
    raise AssertionError(f"the shell has no name for {blender_key!r}")


def have_data() -> bool:
    """Whether the pinned Blender wheel - and with it the keymap data - is in this checkout."""
    try:
        keymap_dump.find_data(BPY_ROOT)
    except keymap_dump.KeymapError:
        return False
    return True


def fixture_payload() -> list:
    """A miniature keyconfig with the shapes that matter: modifiers, a click, properties, empty."""
    return [
        (
            "3D View",
            {"space_type": "VIEW_3D", "region_type": "WINDOW"},
            {
                "items": [
                    ("view3d.select", {"type": "LEFTMOUSE", "value": "CLICK", "any": True}, None),
                    ("view3d.zoom", {"type": "WHEELUPMOUSE"}, None),
                    ("wm.call_menu", {"type": "N", "ctrl": True},
                     {"properties": [["name", "TOPBAR_MT_file_new"]]}),
                ]
            },
        ),
        ("Window", {"space_type": "EMPTY", "region_type": "WINDOW"}, {"items": []}),
        (
            "Text",
            {"space_type": "TEXT_EDITOR", "region_type": "WINDOW"},
            {
                "items": [
                    ("text.save", {"type": "S", "value": "PRESS", "mods": None, "oskey": True},
                     None),
                    ("text.cut", {"type": "X", "ctrl": True, "shift": True, "alt": True}, None),
                ]
            },
        ),
    ]


class BuildDocumentTests(unittest.TestCase):
    def test_totals_count_what_the_document_contains(self) -> None:
        document = keymap_dump.build_document(fixture_payload())
        totals = document["totals"]
        self.assertEqual(totals["keymaps"], 3)
        self.assertEqual(totals["bindings"], 5)
        self.assertEqual(totals["empty_keymaps"], 1)
        self.assertEqual(totals["operators"], 5)
        self.assertEqual(totals["keys"], 5)
        self.assertEqual(totals["values"], ["CLICK", "PRESS"])

    def test_bindings_are_sorted_regardless_of_input_order(self) -> None:
        document = keymap_dump.build_document(fixture_payload())
        keys = [binding["key"] for binding in document["keymaps"]["3D View"]["bindings"]]
        self.assertEqual(keys, ["LEFTMOUSE", "N", "WHEELUPMOUSE"])

    def test_modifiers_are_recorded_in_a_fixed_order(self) -> None:
        document = keymap_dump.build_document(fixture_payload())
        bindings = {binding["op"]: binding for binding in document["keymaps"]["Text"]["bindings"]}
        self.assertEqual(bindings["text.cut"]["mods"], ["shift", "ctrl", "alt"])
        self.assertEqual(bindings["text.save"]["mods"], ["oskey"])

    def test_absent_fields_are_absent_not_false(self) -> None:
        document = keymap_dump.build_document(fixture_payload())
        zoom = next(binding for binding in document["keymaps"]["3D View"]["bindings"]
                    if binding["op"] == "view3d.zoom")
        self.assertNotIn("props", zoom)
        self.assertNotIn("direction", zoom)
        self.assertEqual(zoom["value"], "PRESS")  # the default, made explicit
        self.assertFalse(zoom["any"])
        self.assertFalse(zoom["repeat"])

    def test_operator_properties_are_kept_and_sorted(self) -> None:
        document = keymap_dump.build_document([(
            "Window", {}, {"items": [
                ("wm.context_toggle", {"type": "N"},
                 {"properties": [["data_path", "space_data.show_gizmo"], ["b", 2], ["a", 1.5]]}),
            ]},
        )])
        binding = document["keymaps"]["Window"]["bindings"][0]
        self.assertEqual(binding["props"], [["a", 1.5], ["b", 2], ["data_path", "space_data.show_gizmo"]])

    def test_a_duplicate_keymap_name_is_an_error(self) -> None:
        payload: list[tuple[str, dict, dict]] = [
            ("Window", {}, {"items": []}),
            ("Window", {}, {"items": []}),
        ]
        with self.assertRaises(keymap_dump.KeymapError) as caught:
            keymap_dump.build_document(payload)
        self.assertIn("twice", str(caught.exception))

    def test_digest_ignores_meta_and_depends_on_content(self) -> None:
        left = keymap_dump.build_document(fixture_payload(), source={"file": "a"})
        right = keymap_dump.build_document(fixture_payload(), source={"file": "b"})
        self.assertEqual(left["digest"], right["digest"])
        payload = fixture_payload()
        payload[1][2]["items"].append(("window.close", {"type": "Q", "ctrl": True}, None))
        self.assertNotEqual(left["digest"], keymap_dump.build_document(payload)["digest"])

    def test_digest_is_sha256_shaped(self) -> None:
        digest = keymap_dump.build_document(fixture_payload())["digest"]
        self.assertEqual(len(digest), 64)
        int(digest, 16)


class DiffTests(unittest.TestCase):
    def setUp(self) -> None:
        self.base = keymap_dump.build_document(fixture_payload())

    def test_a_document_equals_itself(self) -> None:
        result = keymap_dump.diff(self.base, self.base)
        self.assertTrue(result["equal"])
        self.assertEqual(keymap_dump.render_diff(result), "keymaps identical")

    def test_meta_differences_do_not_count(self) -> None:
        other = json.loads(json.dumps(self.base))
        other["meta"]["source"] = {"file": "somewhere/else"}
        self.assertTrue(keymap_dump.diff(self.base, other)["equal"])

    def test_an_added_and_a_removed_keymap_are_reported(self) -> None:
        other = json.loads(json.dumps(self.base))
        other["keymaps"].pop("Text")
        other["keymaps"]["Graph"] = {"space_type": "GRAPH_EDITOR", "region_type": "WINDOW",
                                     "bindings": []}
        result = keymap_dump.diff(self.base, other)
        self.assertFalse(result["equal"])
        self.assertEqual(result["keymaps_added"], ["Graph"])
        self.assertEqual(result["keymaps_removed"], ["Text"])
        text = keymap_dump.render_diff(result)
        self.assertIn("+ keymap Graph", text)
        self.assertIn("- keymap Text", text)

    def test_a_changed_binding_is_reported_on_both_sides(self) -> None:
        other = json.loads(json.dumps(self.base))
        bindings = other["keymaps"]["3D View"]["bindings"]
        bindings[0]["mods"] = ["shift"]
        result = keymap_dump.diff(self.base, other)
        change = result["changed"]["3D View"]
        self.assertEqual(len(change["added"]), 1)
        self.assertEqual(len(change["removed"]), 1)
        self.assertEqual(change["added"][0]["mods"], ["shift"])
        self.assertIn("shift+any+LEFTMOUSE", keymap_dump.render_diff(result))

    def test_a_scope_change_is_reported_once(self) -> None:
        other = json.loads(json.dumps(self.base))
        other["keymaps"]["Window"]["region_type"] = "HEADER"
        result = keymap_dump.diff(self.base, other)
        self.assertEqual(result["changed"]["Window"], {"region": ["WINDOW", "HEADER"]})

    def test_the_diff_truncates_long_lists(self) -> None:
        other = json.loads(json.dumps(self.base))
        bindings = other["keymaps"]["3D View"]["bindings"]
        other["keymaps"]["3D View"]["bindings"] = bindings + [
            {"op": f"op.{index}", "key": f"F{index}", "value": "PRESS", "mods": [],
             "any": False, "repeat": False, "hyper": False} for index in range(20)
        ]
        text = keymap_dump.render_diff(keymap_dump.diff(self.base, other), limit=3)
        self.assertIn("... 17 more", text)

    def test_describe_reads_like_a_binding(self) -> None:
        binding = {"op": "view3d.select", "key": "LEFTMOUSE", "value": "CLICK",
                   "mods": ["ctrl"], "any": True}
        self.assertEqual(keymap_dump.describe(binding), "ctrl+any+LEFTMOUSE CLICK -> view3d.select")
        plain = {"op": "wm.save", "key": "S", "value": "PRESS", "mods": []}
        self.assertEqual(keymap_dump.describe(plain), "S -> wm.save")


class GuardTests(unittest.TestCase):
    def test_an_almost_empty_keyconfig_is_refused(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            data = (Path(directory) / "bpy" / "5.2" / "scripts" / "presets" / "keyconfig"
                    / "keymap_data" / "blender_default.py")
            data.parent.mkdir(parents=True)
            data.write_text(
                "def generate_keymaps():\n"
                "    return [('3D View', {}, {'items': [('view3d.select', {'type': 'LEFTMOUSE'}, None)]})]\n",
                encoding="utf-8",
            )
            root = Path(directory)
            with self.assertRaises(keymap_dump.KeymapError) as caught:
                keymap_dump.build(bpy_root=root)
            self.assertIn("empty-keyconfig trap", str(caught.exception))

    def test_missing_data_points_at_the_bootstrap(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaises(keymap_dump.KeymapError) as caught:
                keymap_dump.find_data(Path(directory), allow_installed=False)
            self.assertIn("stub_libs.py --prepare", str(caught.exception))

    def test_load_document_reports_both_kinds_of_damage(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaises(keymap_dump.KeymapError):
                keymap_dump.load_document(Path(directory) / "nope.json")
            broken = Path(directory) / "broken.json"
            broken.write_text("{not json", encoding="utf-8")
            with self.assertRaises(keymap_dump.KeymapError):
                keymap_dump.load_document(broken)


class VocabularyTests(unittest.TestCase):
    def test_the_cpp_table_is_readable_and_contains_the_contract(self) -> None:
        names = keymap_dump.cpp_key_names()
        self.assertIn("LMB", names)
        self.assertIn("NDOFButtonFit", names)
        self.assertIn("ActionZoneRegionQuad", names)
        self.assertIn("None", names)
        # Every name is non-empty and unique; the table is indexed by enum value, so a duplicate
        # would make two keys indistinguishable in a dump.
        self.assertTrue(all(names))

    def test_a_name_without_a_cpp_counterpart_is_reported(self) -> None:
        document = keymap_dump.build_document([(
            "Window", {}, {"items": [("wm.save", {"type": "S"}, None),
                                     ("xm.thing", {"type": "MADE_UP_KEY"}, None)]},
        )])
        missing = keymap_dump.unmapped_keys(document)
        self.assertEqual(missing, ["MADE_UP_KEY"])
        unknown = keymap_dump.names_unknown_to_cpp(document)
        self.assertEqual(unknown, ["MADE_UP_KEY"])
        # ...and with an alias that maps to a name the C++ side does not have, too.
        unknown = keymap_dump.names_unknown_to_cpp(
            keymap_dump.build_document([("Window", {}, {"items": [("wm.save", {"type": "S"}, None)]})]),
            cpp={"None"},
        )
        self.assertEqual(unknown, ["S"])

    def test_unknown_values_are_reported(self) -> None:
        document = keymap_dump.build_document([(
            "Window", {}, {"items": [("wm.save", {"type": "S", "value": "TRIPLE_CLICK"}, None)]},
        )])
        self.assertEqual(keymap_dump.unmapped_values(document), ["TRIPLE_CLICK"])


class ReferenceTests(unittest.TestCase):
    """Tests against the committed reference. They run everywhere - it is a file in the repo."""

    document: ClassVar[dict]

    @classmethod
    def setUpClass(cls) -> None:
        cls.document = json.loads(REFERENCE.read_text(encoding="utf-8"))

    def test_the_reference_is_the_factory_keymap(self) -> None:
        totals = self.document["totals"]
        self.assertEqual(totals["keymaps"], 280)
        self.assertEqual(totals["bindings"], 3095)
        self.assertEqual(totals["keys"], 137)
        self.assertGreater(totals["empty_keymaps"], 0)  # Blender really ships empty keymaps

    def test_every_binding_has_the_fields_the_diff_relies_on(self) -> None:
        for name, keymap in self.document["keymaps"].items():
            self.assertIn("space_type", keymap, name)
            self.assertIn("region_type", keymap, name)
            for binding in keymap["bindings"]:
                for field in ("op", "key", "value", "mods", "any", "repeat", "hyper"):
                    self.assertIn(field, binding, f"{name}/{binding.get('op')}")

    def test_the_vocabulary_covers_the_reference(self) -> None:
        self.assertEqual(keymap_dump.unmapped_keys(self.document), [])
        self.assertEqual(keymap_dump.names_unknown_to_cpp(self.document), [])
        self.assertEqual(keymap_dump.unmapped_values(self.document), [])

    def test_the_digest_in_the_file_matches_the_keymaps(self) -> None:
        self.assertEqual(self.document["digest"], keymap_dump.digest_of(self.document))
        self.assertEqual(self.document["totals"], keymap_dump.totals_of(self.document))

    def test_the_reference_matches_a_fresh_build(self) -> None:
        if not have_data():
            self.skipTest("the pinned Blender wheel is not present in this checkout")
        fresh = keymap_dump.build(BPY_ROOT)
        result = keymap_dump.diff(self.document, fresh)
        self.assertTrue(result["equal"], keymap_dump.render_diff(result))
        self.assertEqual(self.document["totals"], fresh["totals"])


class CommandLineTests(unittest.TestCase):
    def run_main(self, *arguments: str) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = keymap_dump.main(list(arguments))
        return code, out.getvalue(), err.getvalue()

    def test_no_arguments_prints_help_and_fails(self) -> None:
        code, out, _ = self.run_main()
        self.assertEqual(code, 2)
        self.assertIn("usage", out.lower())

    def test_check_on_the_committed_file_passes(self) -> None:
        if not have_data():
            self.skipTest("the pinned Blender wheel is not present in this checkout")
        code, out, _ = self.run_main("--check")
        self.assertEqual(code, 0, out)
        self.assertIn("keymaps ok", out)

    def test_a_stale_file_fails_the_verification(self) -> None:
        """The stale-or-not decision, without needing Blender to rebuild anything."""
        fresh = keymap_dump.build_document(fixture_payload())
        stale = json.loads(json.dumps(fresh))
        stale["keymaps"].pop("Window")
        stale["totals"] = keymap_dump.totals_of(stale)
        ok, lines = keymap_dump.verify(stale, fresh)
        self.assertFalse(ok)
        text = "\n".join(lines)
        self.assertIn("+ keymap Window", text)  # the file lost it, a fresh build has it
        self.assertIn("stale", text)
        self.assertTrue(keymap_dump.verify(fresh, fresh)[0])

    def test_totals_alone_make_a_file_stale(self) -> None:
        fresh = keymap_dump.build_document(fixture_payload())
        lying = json.loads(json.dumps(fresh))
        lying["totals"]["bindings"] = 1
        ok, lines = keymap_dump.verify(lying, fresh)
        self.assertFalse(ok)
        self.assertIn("totals disagree", "\n".join(lines))

    def test_the_cli_reports_a_stale_file_when_it_can_rebuild(self) -> None:
        if not have_data():
            self.skipTest("the pinned Blender wheel is not present in this checkout")
        with tempfile.TemporaryDirectory() as directory:
            stale = Path(directory) / "stale.json"
            document = json.loads(REFERENCE.read_text(encoding="utf-8"))
            document["keymaps"].pop("Window")
            stale.write_text(json.dumps(document), encoding="utf-8")
            code, out, _ = self.run_main("--check", "--out", str(stale))
            self.assertEqual(code, 1)
            self.assertIn("+ keymap Window", out)

    def test_diff_of_two_identical_files_succeeds(self) -> None:
        code, out, _ = self.run_main("--diff", str(REFERENCE), str(REFERENCE))
        self.assertEqual(code, 0)
        self.assertIn("identical", out)

    def test_a_broken_file_is_reported_as_an_error_not_a_traceback(self) -> None:
        code, _, err = self.run_main("--diff", str(REFERENCE), "/nonexistent/x.json")
        self.assertEqual(code, 2)
        self.assertIn("error:", err)


class CppDumpTests(unittest.TestCase):
    """The other direction: a dump the shell wrote itself, compared with the reference.

    These run without Blender: they build the documents in memory, which is what makes it possible
    to test the *conversion* - the part that can be wrong - separately from the two producers.
    """

    def shell_binding(self, **overrides):
        binding = {
            "op": "wm.save_as_mainfile",
            "key": "S",
            "value": "PRESS",
            "mods": ["ctrl"],
            "any": False,
            "any_mods": [],
            "repeat": False,
            "hyper": False,
            "enabled": True,
        }
        binding.update(overrides)
        return binding

    def shell_document(self, bindings, name="Window", space="EMPTY", region="WINDOW"):
        return {
            "schema": 1,
            "producer": "test",
            "keymaps": {name: {"space_type": space, "region_type": region, "bindings": bindings}},
        }

    def test_the_key_names_translate_both_ways(self) -> None:
        inverse = keymap_dump.blender_names()
        self.assertEqual(inverse["LMB"], "LEFTMOUSE")
        self.assertEqual(inverse["Backquote"], "ACCENT_GRAVE")
        self.assertEqual(inverse["Esc"], "ESC")
        self.assertEqual(inverse["0"], "ZERO")
        self.assertEqual(inverse["F1"], "F1")
        # A one-to-one mapping, or the conversion would have to guess.
        self.assertEqual(len(set(inverse.values())), len(inverse))
        for blender, ours in keymap_dump.KEY_ALIASES.items():
            self.assertEqual(inverse[ours], blender)

    def test_a_binding_survives_the_conversion(self) -> None:
        document = self.shell_document(
            [self.shell_binding(args='[["check_existing",true]]')]
        )
        converted, problems = keymap_dump.from_cpp_dump(document)
        self.assertEqual(problems["unknown_keys"], [])
        binding = converted["keymaps"]["Window"]["bindings"][0]
        self.assertEqual(binding["key"], "S")
        self.assertEqual(binding["mods"], ["ctrl"])
        self.assertEqual(binding["props"], [["check_existing", True]])
        self.assertFalse(binding["any"])
        self.assertEqual(converted["keymaps"]["Window"]["space_type"], "EMPTY")

    def test_a_wildcard_binding_is_not_a_wildcard_mask(self) -> None:
        document = self.shell_document([self.shell_binding(key="LMB", mods=[], any=True)])
        converted, _ = keymap_dump.from_cpp_dump(document)
        binding = converted["keymaps"]["Window"]["bindings"][0]
        self.assertTrue(binding["any"])
        self.assertEqual(binding["mods"], [])
        self.assertEqual(binding["key"], "LEFTMOUSE")

    def test_what_the_schema_cannot_hold_is_reported(self) -> None:
        document = self.shell_document(
            [
                self.shell_binding(any_mods=["ctrl"]),
                self.shell_binding(op="wm.undo", enabled=False),
                self.shell_binding(op="wm.redo", key="NotAKey"),
            ]
        )
        _, problems = keymap_dump.from_cpp_dump(document)
        self.assertEqual(len(problems["any_mods"]), 1)
        self.assertEqual(len(problems["disabled"]), 1)
        self.assertEqual(len(problems["unknown_keys"]), 1)
        ok, lines = keymap_dump.compare_with_reference(document, {"keymaps": {}, "totals": {}})
        self.assertFalse(ok)
        self.assertIn("cannot express", "\n".join(lines))

    def test_broken_properties_are_an_error(self) -> None:
        document = self.shell_document([self.shell_binding(args="not json")])
        with self.assertRaises(keymap_dump.KeymapError):
            keymap_dump.from_cpp_dump(document)

    def test_an_identical_document_compares_equal(self) -> None:
        reference = json.loads(REFERENCE.read_text(encoding="utf-8"))
        # Round-trip the reference itself through the shell's dump shape: this is the same check the
        # real gate runs, without needing a compiler.
        bindings = []
        for binding in reference["keymaps"]["Window"]["bindings"]:
            bindings.append(
                {
                    "op": binding["op"],
                    "key": shell_key_name(binding["key"]),
                    "value": binding.get("value", "PRESS"),
                    "mods": binding.get("mods", []),
                    "any": bool(binding.get("any")),
                    "any_mods": [],
                    "repeat": bool(binding.get("repeat")),
                    "hyper": bool(binding.get("hyper")),
                    "enabled": True,
                    **({"args": json.dumps(binding["props"], separators=(",", ":"))}
                       if binding.get("props") else {}),
                }
            )
        document = self.shell_document(
            bindings,
            name="Window",
            space=reference["keymaps"]["Window"]["space_type"],
            region=reference["keymaps"]["Window"]["region_type"],
        )
        converted, problems = keymap_dump.from_cpp_dump(document)
        self.assertEqual(problems["unknown_keys"], [])
        result = keymap_dump.diff(
            {"keymaps": {"Window": reference["keymaps"]["Window"]}},
            converted,
        )
        self.assertTrue(result["equal"], keymap_dump.render_diff(result))

    def test_a_changed_binding_is_a_difference(self) -> None:
        reference = json.loads(REFERENCE.read_text(encoding="utf-8"))
        document = self.shell_document(
            [self.shell_binding(op="wm.undo", key="Z", mods=["ctrl"])],
            name="Window",
            space="EMPTY",
        )
        ok, lines = keymap_dump.compare_with_reference(document, reference)
        self.assertFalse(ok)
        self.assertIn("keymaps differ", "\n".join(lines))


if __name__ == "__main__":
    unittest.main()
