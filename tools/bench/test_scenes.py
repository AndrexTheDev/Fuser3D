# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the scene corpus: the plans, the recording, and the gate's judgement.

No Blender here. Everything that can be checked without it is checked without it - that is the
point of splitting the corpus into `counts()` (pure) and `build()` (needs bpy): the arithmetic in
`counts()` is compared against `bench/budgets.yaml`, against `bench/scenes/reference.json`, and
in CI on every commit. What needs Blender is the measurement, and it runs in its own job.
"""

from __future__ import annotations

import io
import json
import struct
import sys
import unittest
import zlib
from unittest import mock
from pathlib import Path
from types import SimpleNamespace
from typing import Any, cast

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "bench" / "scenes"))
sys.path.insert(0, str(ROOT / "tools" / "bench"))

import run  # noqa: E402
import scenes  # noqa: E402
import yaml_subset  # noqa: E402

REFERENCE = json.loads((ROOT / "bench" / "scenes" / "reference.json").read_text())
BUDGETS = cast("dict[str, Any]", yaml_subset.loads((ROOT / "bench" / "budgets.yaml").read_text()))


class BudgetTest(unittest.TestCase):
    """The corpus contains exactly the scenes the performance contract names."""

    def test_every_budget_scene_has_a_builder(self) -> None:
        self.assertEqual(sorted(BUDGETS["scenes"]), sorted(scenes.BUILDERS))

    def test_targets_match_the_budget_file(self) -> None:
        for name, entry in BUDGETS["scenes"].items():
            target = scenes.TARGETS[name]
            for budget_key, target_key in (("tris", "triangles"), ("objects", "objects"),
                                           ("materials", "materials"), ("lights", "lights"),
                                           ("bones", "bones"), ("keyframes", "keyframe_points"),
                                           ("textures_mb", "texture_mib"),
                                           ("file_mb", "file_mib")):
                if budget_key in entry and target_key in target:
                    self.assertEqual(entry[budget_key], target[target_key],
                                     f"{name}.{budget_key}")

    def test_every_target_is_reachable_at_scale_one(self) -> None:
        """A plan that cannot reach its own budget would make the whole corpus a lie."""
        for name, target in scenes.TARGETS.items():
            counts = scenes.counts(name, 1.0)
            for key, wanted in target.items():
                if key not in counts:
                    continue  # file_mib is judged by the file size, not by a count
                if key in ("texture_mib",):
                    self.assertAlmostEqual(counts[key], wanted, delta=wanted * 0.01)
                else:
                    self.assertGreaterEqual(counts[key], wanted, f"{name}.{key}")


class PlanTest(unittest.TestCase):
    def test_counts_is_pure_and_scales(self) -> None:
        first = scenes.counts("grid_1m", 1.0)
        self.assertEqual(first, scenes.counts("grid_1m", 1.0))
        smaller = scenes.counts("grid_1m", 0.01)
        self.assertLess(smaller["triangles"], first["triangles"])
        self.assertGreater(smaller["triangles"], 0)

    def test_counts_rejects_unknown_names(self) -> None:
        with self.assertRaises(KeyError):
            scenes.counts("does_not_exist")

    def test_unknown_scene_is_not_a_builder(self) -> None:
        self.assertNotIn("does_not_exist", scenes.BUILDERS)

    def test_quad_grid_triangle_arithmetic(self) -> None:
        counts = scenes.counts("grid_1m", 1.0)
        self.assertEqual(counts["triangles"], 2 * counts["polygons"])
        self.assertEqual(counts["vertices"], scenes._grid_size_for_triangles(1_000_000) ** 2)

    def test_city_is_instanced_not_duplicated(self) -> None:
        counts = scenes.counts("city_5m", 1.0)
        self.assertEqual(counts["meshes"], 1)
        self.assertEqual(counts["objects"], 4000)
        self.assertEqual(counts["triangles"], 5_000_000)

    def test_textures_scale_moves_the_images_not_the_objects(self) -> None:
        full = scenes.counts("textures_4k", 1.0)
        small = scenes.counts("textures_4k", 0.01)
        self.assertEqual(full["objects"], small["objects"])
        self.assertAlmostEqual(full["texture_mib"], 3200, delta=1)
        self.assertLess(small["texture_mib"], full["texture_mib"] / 50)

    def test_shading_scene_counts_lights_as_objects(self) -> None:
        counts = scenes.counts("shading_heavy", 1.0)
        self.assertEqual(counts["lights"], 40)
        self.assertEqual(counts["objects"], 41)


class RecordingTest(unittest.TestCase):
    """The committed reference is the contract: it is checked without Blender."""

    def test_reference_covers_every_scene(self) -> None:
        self.assertEqual(REFERENCE["schema"], 1)
        self.assertEqual(sorted(REFERENCE["scenes"]), sorted(scenes.BUILDERS))

    def test_reference_records_the_pinned_blender(self) -> None:
        self.assertTrue(REFERENCE["blender"]["module"].startswith("5.2"))
        self.assertEqual(REFERENCE["blender"]["commit"],
                         "5f2fd03c4701bff02694e06c861d9a4658155710")

    def test_reference_stats_match_the_plan(self) -> None:
        for name, entry in REFERENCE["scenes"].items():
            plan = dict(scenes.counts(name, entry["scale"]),
                        unique_meshes=scenes.counts(name, entry["scale"])["meshes"])
            for key in run.PLAN_KEYS:
                self.assertEqual(plan[key], entry["stats"][key], f"{name}.{key}")

    def test_reference_hash_describes_its_own_stats(self) -> None:
        for name, entry in REFERENCE["scenes"].items():
            self.assertEqual(run.canonical(entry["stats"]), entry["stats_sha256"], name)

    def test_hash_ignores_the_file_size(self) -> None:
        stats = dict(REFERENCE["scenes"]["default"]["stats"])
        moved = dict(stats, file_bytes=stats["file_bytes"] + 1)
        self.assertEqual(run.canonical(stats), run.canonical(moved))

    def test_scaled_scenes_say_why_they_are_scaled(self) -> None:
        for name, entry in REFERENCE["scenes"].items():
            if entry["scale"] < 1.0:
                self.assertIn("limited", entry, name)
                self.assertGreater(len(entry["limited"]), 20, name)
            else:
                self.assertNotIn("limited", entry, name)

    def test_the_io_scene_is_the_size_it_claims(self) -> None:
        entry = REFERENCE["scenes"]["io_100mb"]
        target = scenes.TARGETS["io_100mb"]["file_mib"] * entry["scale"] * 2 ** 20
        self.assertLessEqual(abs(entry["stats"]["file_bytes"] - target), target * 0.1)

    def test_timings_are_observations_only(self) -> None:
        """Seconds are recorded so a reader can see the cost - and never compared."""
        for entry in REFERENCE["scenes"].values():
            self.assertEqual(sorted(entry["seconds"]),
                             ["seconds_build", "seconds_load", "seconds_save"])
            self.assertNotIn("seconds", run.PLAN_KEYS)
            self.assertNotIn("seconds", scenes.COMPARED)


class PngTest(unittest.TestCase):
    """The textures scene writes real files; they have to be valid PNGs."""

    def build(self, size: int = 8, seed: int = 2) -> bytes:
        import tempfile

        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "image.png"
            scenes.write_png(path, size, seed)
            return path.read_bytes()

    def chunks(self, data: bytes) -> list[tuple[bytes, bytes]]:
        self.assertTrue(data.startswith(b"\x89PNG\r\n\x1a\n"))
        position, found = 8, []
        while position < len(data):
            length = struct.unpack(">I", data[position:position + 4])[0]
            kind = data[position + 4:position + 8]
            body = data[position + 8:position + 8 + length]
            found.append((kind, body))
            position += 12 + length
        return found

    def test_header_is_8_bit_rgba(self) -> None:
        header = dict(self.chunks(self.build(8)))[b"IHDR"]
        width, height, depth, colour = struct.unpack(">IIBB", header[:10])
        self.assertEqual((width, height, depth, colour), (8, 8, 8, 6))

    def test_pixels_round_trip_through_zlib(self) -> None:
        data = dict(self.chunks(self.build(8))) [b"IDAT"]
        raw = zlib.decompress(data)
        self.assertEqual(len(raw), 8 * (1 + 4 * 8))
        self.assertEqual(raw[0], 0)  # filter type of the first row
        self.assertEqual(raw[1], 2)  # red = (x + seed), x = 0
        self.assertEqual(raw[4], 0xFF)  # alpha of the first pixel

    def test_crc_is_correct(self) -> None:
        data = self.build(8)
        position = 8
        while position < len(data):
            length = struct.unpack(">I", data[position:position + 4])[0]
            kind = data[position + 4:position + 8]
            body = data[position + 8:position + 8 + length]
            crc = struct.unpack(">I", data[position + 8 + length:position + 12 + length])[0]
            self.assertEqual(crc, zlib.crc32(kind + body) & 0xFFFFFFFF, kind)
            position += 12 + length

    def test_seed_changes_the_bytes(self) -> None:
        self.assertNotEqual(self.build(8, 1), self.build(8, 2))


class FakeBpyTest(unittest.TestCase):
    """`measure()` reads a scene back; a fake scene proves it reads the right things."""

    def mesh(self, name: str, vertices: int, polygons: int, triangles: int):
        mesh = SimpleNamespace(name=name, vertices=[0] * vertices, polygons=[0] * polygons,
                               loop_triangles=[], shape_keys=None)

        def calc() -> None:
            mesh.loop_triangles = [0] * triangles

        mesh.calc_loop_triangles = calc
        return mesh

    def bpy(self, objects, meshes=None, **data):
        scene = SimpleNamespace(objects=objects)
        namespace = SimpleNamespace(
            context=SimpleNamespace(scene=scene),
            data=SimpleNamespace(
                meshes=meshes if meshes is not None else [],
                armatures=data.get("armatures", []),
                actions=data.get("actions", []),
                images=data.get("images", []),
                materials=data.get("materials", []),
            ))
        return namespace

    def test_instances_are_counted_per_object(self) -> None:
        mesh = self.mesh("shared", 4, 2, 4)
        objects = [SimpleNamespace(type="MESH", data=mesh) for _ in range(3)]
        stats = scenes.measure(self.bpy(objects, [mesh]))
        self.assertEqual(stats["unique_meshes"], 1)
        self.assertEqual(stats["triangles"], 12)
        self.assertEqual(stats["vertices"], 12)

    def test_lights_are_objects_meshes_are_not_counted_twice(self) -> None:
        mesh = self.mesh("m", 8, 6, 12)
        objects = [SimpleNamespace(type="MESH", data=mesh), SimpleNamespace(type="LIGHT", data=None)]
        stats = scenes.measure(self.bpy(objects, [mesh]))
        self.assertEqual(stats["objects"], 2)
        self.assertEqual(stats["lights"], 1)
        self.assertEqual(stats["triangles"], 12)

    def test_layered_actions_are_counted(self) -> None:
        curve = SimpleNamespace(keyframe_points=[0] * 25)
        bag = SimpleNamespace(fcurves=[curve, curve])
        action = SimpleNamespace(layers=[SimpleNamespace(strips=[SimpleNamespace(channelbags=[bag])])])
        stats = scenes.measure(self.bpy([], [], actions=[action]))
        self.assertEqual(stats["keyframe_points"], 50)

    def test_flat_actions_are_counted_too(self) -> None:
        action = SimpleNamespace(fcurves=[SimpleNamespace(keyframe_points=[0] * 7)])
        stats = scenes.measure(self.bpy([], [], actions=[action]))
        self.assertEqual(stats["keyframe_points"], 7)

    def test_texture_bytes_are_eight_bit_rgba(self) -> None:
        images = [SimpleNamespace(size=(1024, 1024))]
        stats = scenes.measure(self.bpy([], [], images=images))
        self.assertAlmostEqual(stats["texture_mib"], 4.0, places=3)

    def test_shape_keys_are_counted_per_mesh(self) -> None:
        mesh = self.mesh("m", 3, 1, 1)
        mesh.shape_keys = SimpleNamespace(key_blocks=[0, 0])
        stats = scenes.measure(self.bpy([SimpleNamespace(type="MESH", data=mesh)], [mesh]))
        self.assertEqual(stats["shape_keys"], 2)

    def test_file_size_is_reported_only_when_asked(self) -> None:
        import tempfile

        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "scene.blend"
            path.write_bytes(b"x" * 1234)
            self.assertEqual(scenes.measure(self.bpy([]), path)["file_bytes"], 1234)
            self.assertNotIn("file_bytes", scenes.measure(self.bpy([]), Path(folder) / "no.blend"))


class VerdictTest(unittest.TestCase):
    """The gate's judgement, with synthetic results - no Blender needed."""

    def result(self, scene: str, scale: float, **changes) -> dict:
        loaded = scenes.counts(scene, scale)
        loaded["unique_meshes"] = loaded.pop("meshes")
        loaded.update(changes.pop("loaded", {}))
        return {"scene": scene, "scale": scale, "error": None,
                "built": dict(loaded), "loaded": loaded}

    def reference(self, scene: str, scale: float) -> dict:
        loaded = scenes.counts(scene, scale)
        loaded["unique_meshes"] = loaded.pop("meshes")
        return {"scale": scale, "stats": loaded}

    def test_a_matching_scene_passes(self) -> None:
        ok, problems = run.verdict("grid_1m", 1.0, self.result("grid_1m", 1.0),
                                   self.reference("grid_1m", 1.0))
        self.assertTrue(ok, problems)

    def test_a_scene_that_lost_triangles_fails_against_its_plan(self) -> None:
        ok, problems = run.verdict("grid_1m", 1.0,
                                   self.result("grid_1m", 1.0, loaded={"triangles": 12}),
                                   None)
        self.assertFalse(ok)
        self.assertTrue(any("triangles" in problem for problem in problems), problems)

    def test_a_scene_that_does_not_survive_the_round_trip_fails(self) -> None:
        result = self.result("textures_4k", 0.01)
        result["built"] = dict(result["loaded"], texture_mib=0.0)
        ok, problems = run.verdict("textures_4k", 0.01, result, None)
        self.assertFalse(ok)
        self.assertTrue(any("round trip" in problem for problem in problems), problems)

    def test_a_scene_that_no_longer_matches_the_reference_fails(self) -> None:
        reference = self.reference("city_5m", 1.0)
        reference["stats"]["objects"] = 3999
        ok, problems = run.verdict("city_5m", 1.0, self.result("city_5m", 1.0), reference)
        self.assertFalse(ok)
        self.assertTrue(any("reference" in problem for problem in problems), problems)

    def test_a_changed_file_size_is_not_a_regression(self) -> None:
        """Blender's writer emits a few bytes more or less per run; that is not a scene change."""
        reference = self.reference("default", 1.0)
        reference["stats"]["file_bytes"] = 86_387
        result = self.result("default", 1.0, loaded={"file_bytes": 85_000})
        result["built"] = dict(result["loaded"])
        ok, problems = run.verdict("default", 1.0, result, reference)
        self.assertTrue(ok, problems)

    def test_the_io_scene_is_judged_by_its_file_size(self) -> None:
        result = self.result("io_100mb", 0.01, loaded={"file_bytes": 400_000})
        result["built"] = dict(result["loaded"])
        ok, problems = run.verdict("io_100mb", 0.01, result, None)
        self.assertFalse(ok)
        self.assertTrue(any("file size" in problem for problem in problems), problems)

    def test_the_io_scene_passes_at_its_target(self) -> None:
        result = self.result("io_100mb", 1.0, loaded={"file_bytes": 100 * 2 ** 20})
        result["built"] = dict(result["loaded"])
        ok, problems = run.verdict("io_100mb", 1.0, result, None)
        self.assertTrue(ok, problems)

    def test_a_build_error_is_a_failure_with_the_message(self) -> None:
        ok, problems = run.verdict("grid_1m", 1.0, {"error": "out of memory"}, None)
        self.assertFalse(ok)
        self.assertEqual(problems, ["out of memory"])

    def test_a_float_mismatch_is_reported(self) -> None:
        reference = self.reference("textures_4k", 0.01)
        reference["stats"]["texture_mib"] = 0.0
        ok, problems = run.verdict("textures_4k", 0.01, self.result("textures_4k", 0.01), reference)
        self.assertFalse(ok)
        self.assertTrue(any("texture_mib" in problem for problem in problems), problems)


class RecordTest(unittest.TestCase):
    """Recording must never turn a broken scene into the definition of "unchanged"."""

    def test_a_scene_that_misses_its_plan_is_not_recorded(self) -> None:
        import tempfile

        loaded = scenes.counts("grid_1m", 1.0)
        loaded["unique_meshes"] = loaded.pop("meshes")
        loaded["triangles"] = 12  # a cube, not a million triangles
        broken = {"scene": "grid_1m", "scale": 1.0, "error": None,
                  "built": dict(loaded), "loaded": loaded}
        with tempfile.TemporaryDirectory() as folder:
            target = Path(folder) / "reference.json"
            with mock.patch.object(run, "build", lambda *a, **k: broken), \
                 mock.patch("sys.stdout", io.StringIO()):
                code = run.main(["--record", "--only", "grid_1m", "--reference", str(target),
                                 "--python", sys.executable])
            self.assertEqual(code, 1)
            self.assertFalse(target.exists())

    def test_a_recording_that_goes_wrong_does_not_touch_the_reference(self) -> None:
        import tempfile

        with tempfile.TemporaryDirectory() as folder:
            target = Path(folder) / "reference.json"
            target.write_text('{"schema": 1, "scenes": {"default": {"scale": 1.0}}}')
            broken = {"scene": "grid_1m", "scale": 1.0, "error": "out of memory"}
            with mock.patch.object(run, "build", lambda *a, **k: broken), \
                 mock.patch("sys.stdout", io.StringIO()):
                code = run.main(["--record", "--only", "grid_1m", "--reference", str(target),
                                 "--python", sys.executable])
            self.assertEqual(code, 1)
            self.assertEqual(json.loads(target.read_text())["scenes"], {"default": {"scale": 1.0}})


class CommandLineTest(unittest.TestCase):
    def test_list_needs_no_blender_and_no_reference(self) -> None:
        output = io.StringIO()
        with mock.patch("sys.stdout", output):
            code = run.main(["--list", "--reference", str(ROOT / "bench" / "scenes" / "nope.json")])
        self.assertEqual(code, 0)
        for name in scenes.BUILDERS:
            self.assertIn(name, output.getvalue())

    def test_a_missing_reference_is_pending_not_a_pass(self) -> None:
        with mock.patch("sys.stdout", io.StringIO()):
            code = run.main(["--reference", str(ROOT / "bench" / "scenes" / "nope.json")])
        self.assertEqual(code, 3)

    def test_scale_without_record_is_refused(self) -> None:
        with self.assertRaises(SystemExit), mock.patch("sys.stderr", io.StringIO()):
            run.main(["--scale", "0.5"])

    def test_recording_below_scale_one_needs_a_reason(self) -> None:
        with self.assertRaises(SystemExit), mock.patch("sys.stderr", io.StringIO()):
            run.main(["--record", "--scale", "0.5", "--only", "io_100mb"])

    def test_unknown_scene_is_refused(self) -> None:
        with self.assertRaises(SystemExit), mock.patch("sys.stderr", io.StringIO()):
            run.main(["--list", "--only", "nope"])


if __name__ == "__main__":
    unittest.main()
