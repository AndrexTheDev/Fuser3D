#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the committed golden file and for the comparison that guards it.

Two things are checked here that a run of the gate itself cannot check: that the file is
*complete enough to mean something* (every scene has its hashes, every skipped format says
why), and that a difference is reported in a way that names the file and the counts instead
of printing two hashes and leaving the reader to guess.
"""

from __future__ import annotations

import contextlib
import io
import json
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import run as export_run  # noqa: E402

GOLDEN = HERE / "golden.json"


class GoldenFileTest(unittest.TestCase):
    def setUp(self):
        self.golden = json.loads(GOLDEN.read_text(encoding="utf-8"))

    def test_schema_and_reference_version(self):
        self.assertEqual(self.golden["schema"], 1)
        # The corpus is only worth something if it was produced by the Blender the project
        # tracks; a golden file from another version measures another product.
        self.assertTrue(self.golden["blender"].startswith("5.2"),
                        f"golden file says {self.golden['blender']!r}")

    def test_every_scene_declares_its_purpose_and_its_size(self):
        for name, scene in self.golden["scenes"].items():
            with self.subTest(scene=name):
                self.assertGreater(len(scene["purpose"]), 10)
                self.assertIn("objects", scene["scene"]["stats"])

    def test_every_scene_has_the_text_formats(self):
        # OBJ, STL and PLY need no ctypes and are therefore measurable on every machine.
        for name, scene in self.golden["scenes"].items():
            for fmt in ("obj", "stl", "ply"):
                with self.subTest(scene=name, format=fmt):
                    self.assertIn(fmt, scene["formats"])
                    self.assertGreater(scene["formats"][fmt]["sizes"]["scene." + fmt], 0)

    def test_hashes_are_full_length_and_counts_are_positive(self):
        for name, scene in self.golden["scenes"].items():
            for fmt, data in scene["formats"].items():
                with self.subTest(scene=name, format=fmt):
                    for digest in data["sha256"].values():
                        self.assertRegex(digest, r"^[0-9a-f]{64}$")
                    self.assertTrue(any(value > 0 for value in data["counts"].values()))

    def test_every_hash_says_what_was_canonicalised(self):
        # An empty note list would mean "these exports are byte-identical without help", which
        # is false for every format here: OBJ writes a version comment, STL a header, glTF a
        # generator string.
        for name, scene in self.golden["scenes"].items():
            for fmt, data in scene["formats"].items():
                with self.subTest(scene=name, format=fmt):
                    self.assertTrue(data["notes"], "no notes: nothing was canonicalised?")

    def test_a_shimmed_interpreter_says_so(self):
        # Every hash in this file came from an interpreter without `_ctypes`, where the glTF
        # exporter needs a module it never calls. That is recorded per scene - a golden hash
        # whose provenance is invisible is a hash somebody will argue about later.
        for name, scene in self.golden["scenes"].items():
            environment = scene.get("environment")
            if environment:
                with self.subTest(scene=name):
                    self.assertIn("ctypes shim", environment)

    def test_gltf_is_measured_after_all(self):
        # The first version of this file had glTF as "pending" because the interpreter cannot
        # import ctypes. The exporter only needs the *name* to exist, so the promise "5 formats"
        # is kept rather than documented away.
        for name, scene in self.golden["scenes"].items():
            for fmt in ("gltf", "glb"):
                with self.subTest(scene=name, format=fmt):
                    self.assertIn("sha256", scene["formats"][fmt])

    def test_the_corpus_grew_with_a_feature_not_a_copy(self):
        purposes = [scene["purpose"] for scene in self.golden["scenes"].values()]
        self.assertEqual(len(purposes), len(set(purposes)))


class DifferenceTest(unittest.TestCase):
    def measured(self, sha="a" * 64, counts=None, stats=None):
        return {
            "scene": "simple",
            "scene_stats": stats if stats is not None else {"objects": 1},
            "formats": {"obj": {"sha256": {"scene.obj": sha}, "sizes": {"scene.obj": 100},
                                "counts": counts or {"vertices": 8}, "notes": ["x"]}},
        }

    def expected(self, sha="a" * 64, counts=None):
        return {
            "scene": {"stats": {"objects": 1}},
            "formats": {"obj": {"sha256": {"scene.obj": sha}, "sizes": {"scene.obj": 100},
                                "counts": counts or {"vertices": 8}, "notes": ["x"]}},
        }

    def test_a_match_is_not_a_problem(self):
        self.assertEqual(export_run.differences(self.measured(), self.expected()), [])

    def test_a_changed_hash_names_the_file_and_both_count_dictionaries(self):
        problems = export_run.differences(self.measured(), self.expected(sha="b" * 64))
        self.assertEqual(len(problems), 1)
        self.assertIn("obj/scene.obj", problems[0])
        self.assertIn("vertices", problems[0])

    def test_growing_geometry_is_visible_as_a_count_change(self):
        problems = export_run.differences(
            self.measured(sha="b" * 64, counts={"vertices": 9}),
            self.expected(counts={"vertices": 8}))
        self.assertTrue(any("'vertices': 9" in problem and "'vertices': 8" in problem
                            for problem in problems))

    def test_a_changed_note_list_is_a_change_of_the_contract(self):
        measured = self.measured()
        measured["formats"]["obj"]["notes"] = ["comment lines removed"]
        problems = export_run.differences(measured, self.expected())
        self.assertTrue(any("canonicalisation notes changed" in problem for problem in problems))

    def test_a_format_missing_from_the_golden_file_is_reported(self):
        problems = export_run.differences(self.measured(), {"scene": {"stats": {"objects": 1}},
                                                            "formats": {}})
        self.assertTrue(any("not in the golden file" in problem for problem in problems))

    def test_a_file_that_disappeared_is_reported(self):
        expected = self.expected()
        expected["formats"]["obj"]["sha256"]["buffer0.bin"] = "c" * 64
        problems = export_run.differences(self.measured(), expected)
        self.assertTrue(any("gone now" in problem for problem in problems))

    def test_a_scene_that_does_not_build_is_one_clear_problem(self):
        measured = {"scene": "simple", "formats": {}, "scene_stats": {},
                    "error": {"stage": "build", "type": "RuntimeError", "message": "boom"}}
        problems = export_run.differences(measured, self.expected())
        self.assertEqual(len(problems), 1)
        self.assertIn("failed in build", problems[0])

    def test_an_environment_gap_is_skipped_rather_than_failed(self):
        measured = self.measured()
        measured["formats"]["gltf"] = {"environment": "this Python is built without _ctypes"}
        self.assertEqual(export_run.differences(measured, self.expected()), [])


class ListTest(unittest.TestCase):
    def test_list_needs_no_blender(self):
        # `--list` is what a reviewer runs before trusting the corpus; it must not require the
        # 3-minute toolchain.
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer):
            self.assertEqual(export_run.main(["--list"]), 0)
        output = buffer.getvalue()
        self.assertIn("unicode", output)
        self.assertIn("golden pairs", output)


if __name__ == "__main__":
    unittest.main()
