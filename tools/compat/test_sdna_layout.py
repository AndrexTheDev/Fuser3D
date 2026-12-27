# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the measured theme-DNA layout.

The reference numbers here were produced by gcc reading the pinned header, not by hand. The
tests pin the ones a theme writer depends on and check the two descriptions against each other:
the compiler's bytes and the parser's declarations.
"""

from __future__ import annotations

import contextlib
import io
import json
import shutil
import sys
import tempfile
import unittest
from typing import ClassVar
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import sdna_layout as layout

ROOT = layout.ROOT
HAVE_COMPILER = bool(shutil.which("gcc") or shutil.which("cc"))


class ReferenceTest(unittest.TestCase):
    reference: ClassVar[dict]
    structs: ClassVar[dict]

    @classmethod
    def setUpClass(cls) -> None:
        cls.reference = layout.load_committed()
        cls.structs = cls.reference["structs"]

    def test_abi_is_lp64(self) -> None:
        self.assertEqual(self.reference["abi"]["pointer_size"], 8)
        self.assertEqual(self.reference["abi"]["model"], "lp64")

    def test_header_is_pinned(self) -> None:
        header = self.reference["header"]
        self.assertEqual(header["upstream"]["tag"], "v5.2.5")
        self.assertEqual(len(header["sha256"]), 64)
        self.assertGreater(header["bytes"], 10_000)

    def test_known_sizes(self) -> None:
        # Measured by gcc against the pinned header; a change here means the DNA changed.
        self.assertEqual(self.structs["bTheme"]["size"], 15576)
        self.assertEqual(self.structs["ThemeSpace"]["size"], 712)
        self.assertEqual(self.structs["uiWidgetColors"]["size"], 40)
        self.assertEqual(self.structs["ThemeUI"]["size"], 1064)
        self.assertEqual(self.structs["uiFont"]["size"], 1048)

    def test_btheme_starts_with_listbase_then_name(self) -> None:
        fields = {f["name"]: f for f in self.structs["bTheme"]["fields"]}
        self.assertEqual((fields["next"]["offset"], fields["next"]["size"]), (0, 8))
        self.assertEqual((fields["prev"]["offset"], fields["prev"]["size"]), (8, 8))
        self.assertEqual((fields["name"]["offset"], fields["name"]["size"]), (16, 64))
        self.assertNotIn("pointer", fields["name"])

    def test_every_struct_is_covered(self) -> None:
        parsed = layout.parse_structs(layout.HEADER.read_text(encoding="utf-8"))
        self.assertEqual(set(parsed), set(self.structs))
        self.assertEqual(len(self.structs), 19)

    def test_members_never_overlap(self) -> None:
        for name, struct in self.structs.items():
            end = 0
            for field in struct["fields"]:
                self.assertGreaterEqual(field["offset"], end, f"{name}.{field['name']} overlaps")
                end = field["offset"] + field["size"]
            self.assertLessEqual(end, struct["size"], name)

    def test_padding_is_visible_not_hidden(self) -> None:
        # sizeof is never smaller than the sum of the members, and at least one struct carries
        # padding. Both numbers are committed so nobody "fixes" the difference by hand.
        padded = []
        for name, struct in self.structs.items():
            used = sum(f["size"] for f in struct["fields"])
            self.assertLessEqual(used, struct["size"], name)
            if used < struct["size"]:
                padded.append(name)
        self.assertTrue(padded, "expected at least one padded struct in the theme DNA")

    def test_arrays_are_counted(self) -> None:
        fields = {f["name"]: f for f in self.structs["bTheme"]["fields"]}
        self.assertEqual(fields["filepath"]["array"], 1024)
        self.assertEqual(fields["filepath"]["size"], 1024)


class ProbeTest(unittest.TestCase):
    def test_parser_reports_types_and_pointers(self) -> None:
        structs = layout.parse_structs(layout.HEADER.read_text(encoding="utf-8"))
        members = {m.name: m for m in structs["uiFont"].members}
        self.assertTrue(members["next"].pointer)
        self.assertEqual(members["next"].type, "struct uiFont")
        self.assertEqual(members["filepath"].array, 1024)

    def test_function_pointers_are_refused(self) -> None:
        source = "typedef struct Bad { void (*callback)(int); } Bad;"
        with self.assertRaises(layout.LayoutError):
            layout.parse_structs(source)

    def test_unknown_types_are_refused(self) -> None:
        # Two halves, on purpose: parsing accepts the declaration (an unknown type is not a
        # syntax error), and the validator is what refuses it, because only the validator has
        # to compute a size. Asserting both keeps the split honest.
        source = "typedef struct Bad { Mystery x; } Bad;"
        parsed = layout.parse_structs(source)
        self.assertEqual(parsed["Bad"].members[0].type, "Mystery")
        with self.assertRaises(layout.LayoutError):
            layout._validate({"Bad": {"size": 4, "fields": [
                {"name": "x", "type": "Mystery", "offset": 0, "size": 4}]}}, 8)

    def test_wrong_pointer_size_is_refused(self) -> None:
        reference = {"S": {"size": 8, "fields": [
            {"name": "p", "type": "struct S", "offset": 0, "size": 8, "pointer": True}]}}
        with self.assertRaises(layout.LayoutError):
            layout._validate(reference, 4)

    def test_missing_compiler_is_an_error_not_a_crash(self) -> None:
        with self.assertRaises(layout.LayoutError):
            layout.compile_and_run("int main(void){return 0;}", cc="/nonexistent/compiler")

    @unittest.skipUnless(HAVE_COMPILER, "no C compiler")
    def test_probe_measures_a_known_struct(self) -> None:
        source = (
            "typedef struct Probe { char a; int b; char c[3]; void *p; } Probe;"
        )
        structs = layout.parse_structs(source)
        source = layout.probe_source(structs, include=None, extra_source=source)
        pointer, measured = layout.parse_probe(layout.compile_and_run(source))
        self.assertEqual(pointer, 8)
        self.assertEqual(measured["Probe"]["size"], 24)
        by_name = {f["name"]: f for f in measured["Probe"]["fields"]}
        self.assertEqual(by_name["b"]["offset"], 4)   # padding after the char
        self.assertEqual(by_name["c"]["offset"], 8)
        self.assertEqual(by_name["p"]["offset"], 16)


class PathTest(unittest.TestCase):
    reference: ClassVar[dict]

    @classmethod
    def setUpClass(cls) -> None:
        cls.reference = layout.load_committed()

    def test_nested_offset_is_absolute(self) -> None:
        chain = layout.resolve_path(self.reference, "tui.editor_border")
        self.assertEqual([entry["name"] for entry in chain], ["tui", "editor_border"])
        self.assertEqual(chain[-1]["absolute_offset"], chain[0]["absolute_offset"] + 914)

    def test_first_member_of_first_member(self) -> None:
        chain = layout.resolve_path(self.reference, "tui.wcol_regular.outline")
        self.assertEqual(chain[-1]["absolute_offset"], chain[0]["absolute_offset"])

    def test_unknown_member_is_refused(self) -> None:
        with self.assertRaises(layout.LayoutError):
            layout.resolve_path(self.reference, "tui.no_such_colour")

    def test_pointers_are_not_followed(self) -> None:
        with self.assertRaises(layout.LayoutError):
            layout.resolve_path(self.reference, "next.name")

    def test_every_mapped_token_resolves(self) -> None:
        # The theme map drives what Sculper writes into a .blend: every path in it must exist
        # at a measured offset, or a colour would be written into unrelated memory fields.
        mapping = json.loads(
            (ROOT / "branding" / "theme" / "btheme-map.json").read_text(encoding="utf-8")
        )
        self.assertEqual(len(mapping["entries"]), 194)
        for entry in mapping["entries"]:
            chain = layout.resolve_path(self.reference, entry["path"])
            terminal = chain[-1]
            self.assertEqual(terminal["size"], 4, entry["path"])
            self.assertLess(terminal["absolute_offset"] + terminal["size"],
                            self.reference["structs"]["bTheme"]["size"])


class GateTest(unittest.TestCase):
    @unittest.skipUnless(HAVE_COMPILER, "no C compiler")
    def test_check_mode_passes_on_the_repository(self) -> None:
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(layout.main(["--check"]), 0)

    @unittest.skipUnless(HAVE_COMPILER, "no C compiler")
    def test_check_mode_detects_a_stale_reference(self) -> None:
        reference = layout.load_committed()
        reference["structs"]["ThemeUI"]["fields"][0]["offset"] += 4
        with tempfile.TemporaryDirectory() as tmp:
            stale = Path(tmp) / "layout.json"
            stale.write_text(json.dumps(reference), encoding="utf-8")
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(layout.main(["--check", "--output", str(stale)]), 1)

    def test_struct_dump_is_readable(self) -> None:
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            self.assertEqual(layout.main(["--struct", "uiWidgetColors"]), 0)
        self.assertIn("uiWidgetColors", buffer.getvalue())

    def test_path_dump_is_readable(self) -> None:
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            self.assertEqual(layout.main(["--path", "tui.editor_border"]), 0)
        self.assertIn("editor_border", buffer.getvalue())

    def test_unknown_struct_is_an_error(self) -> None:
        self.assertEqual(layout.main(["--struct", "NotAStruct"]), 2)


if __name__ == "__main__":
    unittest.main()
