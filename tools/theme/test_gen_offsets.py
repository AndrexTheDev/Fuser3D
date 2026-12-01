# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the generated C++ offset headers.

The headers are the bridge between a Python measurement and the C++ core, so the tests check
that the bridge carries the right numbers: one constant per mapped path, values equal to the
measured absolute offsets, unique valid identifiers, and a check header that fails loudly when
the layout reference goes stale.
"""

from __future__ import annotations

import contextlib
import io
import json
import re
import sys
import tempfile
import unittest
from typing import ClassVar
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import gen_offsets as go
import sdna_layout

ROOT = go.ROOT


class NameTest(unittest.TestCase):
    def test_paths_become_camel_case(self) -> None:
        self.assertEqual(go.constant_name("tui.editor_border"), "kOffsetTuiEditorBorder")
        self.assertEqual(
            go.constant_name("common.curves.handle_free"), "kOffsetCommonCurvesHandleFree"
        )
        self.assertEqual(
            go.constant_name("space_statusbar.text"), "kOffsetSpaceStatusbarText"
        )

    def test_names_are_valid_unique_identifiers(self) -> None:
        paths = go.load_mapping_paths()
        names = [go.constant_name(path) for path in paths]
        self.assertEqual(len(names), len(set(names)), "two paths collide on one identifier")
        for name in names:
            self.assertRegex(name, r"^kOffset[A-Za-z0-9]+$")


class HeaderTest(unittest.TestCase):
    offsets: ClassVar[str]
    check: ClassVar[str]
    layout: ClassVar[dict]
    paths: ClassVar[list[str]]

    @classmethod
    def setUpClass(cls) -> None:
        cls.offsets, cls.check = go.build()
        cls.layout = json.loads(go.LAYOUT.read_text(encoding="utf-8"))
        cls.paths = go.load_mapping_paths()

    def test_one_constant_per_field_plus_sizeof(self) -> None:
        constants = re.findall(r"inline constexpr std::size_t (k\w+) = (\d+);", self.offsets)
        names = {name for name, _ in constants}
        self.assertIn("kSizeofBTheme", names)
        for path in self.paths:
            self.assertIn(go.constant_name(path), names)

    def test_values_are_the_measured_offsets(self) -> None:
        values = dict(
            (name, int(value))
            for name, value in re.findall(
                r"inline constexpr std::size_t (k\w+) = (\d+);", self.offsets
            )
        )
        self.assertEqual(values["kSizeofBTheme"], 15576)
        for path in self.paths:
            expected = sdna_layout.resolve_path(self.layout, path)[-1]["absolute_offset"]
            self.assertEqual(values[go.constant_name(path)], expected, path)

    def test_provenance_is_in_the_header(self) -> None:
        header = self.layout["header"]
        self.assertIn(header["upstream"]["tag"], self.offsets)
        self.assertIn(header["upstream"]["commit"][:12], self.offsets)
        self.assertIn("DNA_theme_types.h", self.offsets)

    def test_check_header_asserts_every_field(self) -> None:
        asserts = re.findall(r"^static_assert\(", self.check, re.M)
        self.assertEqual(len(asserts), len(self.paths) + 1, "one assert per field plus sizeof")
        for path in self.paths:
            self.assertIn(go.constant_name(path), self.check)
        self.assertIn("blender::bTheme", self.check)
        self.assertIn("DNA_theme_types.h", self.check)

    def test_check_header_counts_its_fields(self) -> None:
        self.assertIn(f"kFieldCount = {len(self.paths)}", self.check)

    def test_headers_are_deterministic(self) -> None:
        again_offsets, again_check = go.build()
        self.assertEqual(again_offsets, self.offsets)
        self.assertEqual(again_check, self.check)


class GateTest(unittest.TestCase):
    def run_quiet(self, args: list[str]) -> tuple[int, str]:
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = go.main(args)
        return code, out.getvalue() + err.getvalue()

    def test_check_mode_on_the_repository(self) -> None:
        code, output = self.run_quiet(["--check"])
        self.assertEqual(code, 0, output)
        self.assertIn("194 fields", output)

    def test_check_mode_detects_a_stale_header(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            saved = (go.OFFSETS_OUT, go.CHECK_OUT)
            go.OFFSETS_OUT = Path(tmp) / "offsets.h"
            go.CHECK_OUT = Path(tmp) / "check.h"
            try:
                self.assertEqual(self.run_quiet([])[0], 0)
                go.OFFSETS_OUT.write_text("// hand edited\n", encoding="utf-8")
                code, output = self.run_quiet(["--check"])
                self.assertEqual(code, 1)
                self.assertIn("stale", output)
            finally:
                go.OFFSETS_OUT, go.CHECK_OUT = saved

    def test_check_mode_reports_missing_headers(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            saved = (go.OFFSETS_OUT, go.CHECK_OUT)
            go.OFFSETS_OUT = Path(tmp) / "none.h"
            go.CHECK_OUT = Path(tmp) / "none2.h"
            try:
                code, output = self.run_quiet(["--check"])
                self.assertEqual(code, 1)
                self.assertIn("missing", output)
            finally:
                go.OFFSETS_OUT, go.CHECK_OUT = saved

    def test_missing_layout_is_a_message(self) -> None:
        saved = go.LAYOUT
        go.LAYOUT = Path("/nonexistent/layout.json")
        try:
            code, output = self.run_quiet(["--check"])
            self.assertEqual(code, 1)
            self.assertIn("sdna_layout.py", output)
        finally:
            go.LAYOUT = saved

    def test_output_option_writes_elsewhere(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "offsets.h"
            code, _ = self.run_quiet(["--output", str(target)])
            self.assertEqual(code, 0)
            self.assertEqual(target.read_text(encoding="utf-8"), go.build()[0])


class CommittedHeaderTest(unittest.TestCase):
    def test_committed_headers_match_the_generator(self) -> None:
        offsets, check = go.build()
        self.assertEqual(go.OFFSETS_OUT.read_text(encoding="utf-8"), offsets)
        self.assertEqual(go.CHECK_OUT.read_text(encoding="utf-8"), check)

    def test_cpp_test_uses_the_generated_check_header(self) -> None:
        source = (ROOT / "sculper" / "tests" / "test_btheme_offsets.cc").read_text(
            encoding="utf-8"
        )
        self.assertIn("sculper/btheme_offsets_check.h", source)

    def test_makefile_builds_the_offsets_test(self) -> None:
        makefile = (ROOT / "sculper" / "tests" / "Makefile").read_text(encoding="utf-8")
        self.assertIn("test_btheme_offsets", makefile)
        self.assertIn("sdna/upstream", makefile)


if __name__ == "__main__":
    unittest.main()
