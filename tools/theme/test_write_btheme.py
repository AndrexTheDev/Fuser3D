# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the bTheme byte image.

The image is the thing that would end up in a .blend, so the tests care about three things:
the bytes are exactly sizeof(bTheme), every colour sits at the offset the compiler measured, and
reading the image back the way a reader would finds what the tokens say.
"""

from __future__ import annotations

import contextlib
import hashlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path
from typing import ClassVar

sys.path.insert(0, str(Path(__file__).resolve().parent))

import write_btheme as wb

ROOT = wb.ROOT


class ImageTest(unittest.TestCase):
    # `setUpClass` assigns these, and mypy cannot see through that; declaring them as
    # `ClassVar` is what makes the annotations part of the class rather than of one instance.
    layout: ClassVar[dict]
    image: ClassVar[bytes]
    description: ClassVar[dict]
    struct: ClassVar[dict]
    fields: ClassVar[dict[str, dict]]

    @classmethod
    def setUpClass(cls) -> None:
        cls.layout = wb.load_layout()
        cls.image, cls.description = wb.build_image(cls.layout)
        cls.struct = cls.layout["structs"]["bTheme"]
        cls.fields = {f["path"]: f for f in cls.description["fields"]}

    def test_size_is_sizeof_btheme(self) -> None:
        self.assertEqual(len(self.image), 15576)
        self.assertEqual(self.description["size"], self.struct["size"])

    def test_name_is_written_and_null_padded(self) -> None:
        field = self.fields["name"]
        self.assertEqual(field["offset"], 16)
        raw = self.image[16:16 + field["size"]]
        self.assertEqual(raw.split(b"\0", 1)[0], b"Sculper Dark")
        self.assertEqual(set(raw[len(b"Sculper Dark"):]), {0})

    def test_every_colour_lands_at_the_measured_offset(self) -> None:
        # Three paths at three depths, with offsets from the gcc probe:
        self.assertEqual(self.fields["tui.editor_border"]["offset"], 2018)
        self.assertEqual(self.fields["tui.wcol_regular.outline"]["offset"], 1104)
        self.assertEqual(self.fields["common.curves.handle_free"]["offset"], 2312)
        self.assertEqual(self.fields["space_statusbar.text"]["offset"], 13776)

    def test_bytes_are_rgba_in_order(self) -> None:
        tokens = json.loads(wb.TOKENS.read_text(encoding="utf-8"))
        expected = tokens["color"]["accent"]["green"]
        field = self.fields["tui.wcol_regular.inner_sel"]
        written = self.image[field["offset"]:field["offset"] + 4]
        self.assertEqual("#" + written.hex()[:6], expected.lower())
        self.assertEqual(written[3], 0xFF)

    def test_194_colours_and_no_duplicate_offsets(self) -> None:
        colours = [f for f in self.description["fields"] if f["kind"] == "rgba"]
        self.assertEqual(len(colours), 194)
        offsets = [f["offset"] for f in self.description["fields"]]
        self.assertEqual(len(offsets), len(set(offsets)))

    def test_nothing_is_written_outside_a_field(self) -> None:
        self.assertEqual(wb.unmapped_bytes(self.image, self.description), 0)

    def test_build_is_deterministic(self) -> None:
        again, description = wb.build_image(self.layout)
        self.assertEqual(again, self.image)
        self.assertEqual(description, self.description)

    def test_manifest_pins_its_inputs(self) -> None:
        layout_hash = hashlib.sha256(wb.LAYOUT.read_bytes()).hexdigest()
        self.assertEqual(self.description["layout"]["sha256"], layout_hash)
        self.assertEqual(self.description["mapping"]["entries"], 194)
        self.assertEqual(self.description["mapping"]["required"], 31)
        self.assertEqual(self.description["image_sha256"], hashlib.sha256(self.image).hexdigest())


class DecodeTest(unittest.TestCase):
    layout: ClassVar[dict]
    image: ClassVar[bytes]
    description: ClassVar[dict]

    @classmethod
    def setUpClass(cls) -> None:
        cls.layout = wb.load_layout()
        cls.image, cls.description = wb.build_image(cls.layout)

    def test_round_trip_is_clean(self) -> None:
        self.assertEqual(wb.decode(self.image, self.layout, self.description), [])

    def test_a_single_changed_byte_is_reported(self) -> None:
        broken = bytearray(self.image)
        broken[2018] ^= 0xFF  # tui.editor_border
        problems = wb.decode(bytes(broken), self.layout, self.description)
        self.assertTrue(any("tui.editor_border" in p for p in problems), problems)

    def test_wrong_size_is_reported(self) -> None:
        problems = wb.decode(self.image[:-4], self.layout, self.description)
        self.assertTrue(any("bytes" in p for p in problems), problems)

    def test_wrong_name_is_reported(self) -> None:
        broken = bytearray(self.image)
        broken[16:28] = b"Other Theme\x00"
        problems = wb.decode(bytes(broken), self.layout, self.description)
        self.assertTrue(any("name field" in p for p in problems), problems)


class GuardTest(unittest.TestCase):
    def test_overlapping_fields_are_refused(self) -> None:
        with self.assertRaises(wb.WriteError):
            wb._assert_no_overlap([
                {"path": "a", "offset": 0, "size": 4},
                {"path": "b", "offset": 2, "size": 4},
            ])

    def test_pointers_are_refused(self) -> None:
        layout = wb.load_layout()
        with self.assertRaises(wb.WriteError):
            wb.field_for(layout, "next")

    def test_unknown_paths_are_refused(self) -> None:
        layout = wb.load_layout()
        with self.assertRaises(wb.WriteError):
            wb.field_for(layout, "tui.no_such_colour")

    def test_missing_layout_is_a_message_not_a_traceback(self) -> None:
        with self.assertRaises(wb.WriteError):
            wb.load_layout(Path("/nonexistent/layout.json"))

    def test_overlong_theme_name_is_refused(self) -> None:
        original = wb.THEME_NAME
        wb.THEME_NAME = "x" * 64
        try:
            with self.assertRaises(wb.WriteError):
                wb.build_image(wb.load_layout())
        finally:
            wb.THEME_NAME = original


class GateTest(unittest.TestCase):
    def run_quiet(self, args: list[str]) -> int:
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            return wb.main(args)

    def test_check_mode_on_the_repository(self) -> None:
        self.assertEqual(self.run_quiet(["--check"]), 0)

    def test_verify_mode_on_the_repository(self) -> None:
        self.assertEqual(self.run_quiet(["--verify"]), 0)

    def test_report_mode_runs(self) -> None:
        self.assertEqual(self.run_quiet(["--report"]), 0)

    def test_check_mode_detects_a_stale_manifest(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_bin = Path(tmp) / "btheme.bin"
            tmp_json = Path(tmp) / "btheme.json"
            saved = (wb.BIN_OUT, wb.JSON_OUT)
            wb.BIN_OUT, wb.JSON_OUT = tmp_bin, tmp_json
            try:
                self.assertEqual(self.run_quiet([]), 0)
                manifest = json.loads(tmp_json.read_text(encoding="utf-8"))
                manifest["fields"][1]["offset"] += 4
                tmp_json.write_text(json.dumps(manifest), encoding="utf-8")
                self.assertEqual(self.run_quiet(["--check"]), 1)

                # Restore the manifest and corrupt a colour byte instead: the byte comparison
                # must catch it, not just the manifest comparison.
                tmp_json.write_text(
                    (saved[1]).read_text(encoding="utf-8"), encoding="utf-8"
                )
                data = bytearray(tmp_bin.read_bytes())
                data[2018] ^= 0xFF  # tui.editor_border
                tmp_bin.write_bytes(bytes(data))
                self.assertEqual(self.run_quiet(["--check"]), 1)
            finally:
                wb.BIN_OUT, wb.JSON_OUT = saved

    def test_check_mode_reports_missing_files(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            saved = (wb.BIN_OUT, wb.JSON_OUT)
            wb.BIN_OUT, wb.JSON_OUT = Path(tmp) / "none.bin", Path(tmp) / "none.json"
            try:
                self.assertEqual(self.run_quiet(["--check"]), 1)
            finally:
                wb.BIN_OUT, wb.JSON_OUT = saved


class ArtifactTest(unittest.TestCase):
    def test_committed_artifacts_exist(self) -> None:
        self.assertTrue(wb.BIN_OUT.is_file())
        self.assertTrue(wb.JSON_OUT.is_file())
        self.assertEqual(wb.BIN_OUT.stat().st_size, 15576)

    def test_committed_manifest_matches_the_image(self) -> None:
        manifest = json.loads(wb.JSON_OUT.read_text(encoding="utf-8"))
        self.assertEqual(
            manifest["image_sha256"], hashlib.sha256(wb.BIN_OUT.read_bytes()).hexdigest()
        )
        self.assertEqual(manifest["theme_name"], "Sculper Dark")


if __name__ == "__main__":
    unittest.main()
