# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the benchmark orchestrator.

Everything here runs against a stub application that speaks the frame protocol. That is not a
workaround for a missing renderer - it is the point: the aggregation, the crash handling and the
hand-off to the budget gate are the parts that must be right before anything is measured for real.
"""

from __future__ import annotations

import contextlib
import io
import json
import os
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "bench"))
sys.path.insert(0, str(ROOT / "tools" / "bench"))

import run_bench as rb  # noqa: E402

STUB = textwrap.dedent(
    """
    import json, os, sys, time

    frames = int(sys.argv[sys.argv.index("--frames") + 1])
    value = float(os.environ.get("STUB_FRAME_MS", "10"))
    slow = float(os.environ.get("STUB_SLEEP", "0"))
    print(json.dumps({"build": "0.0.0+stub", "gpu": "stub-gpu", "driver": "9.9"}))
    for index in range(frames):
        print(json.dumps({
            "frame": index,
            "frame_ms": value + (index % 3) * 0.5,
            "counters": {"draw_calls": 40 + index % 5, "heap_allocations_per_frame": 0},
        }))
        if slow:
            time.sleep(slow)
    if os.environ.get("STUB_FAIL"):
        sys.stderr.write("boom: device lost\\n")
        sys.exit(int(os.environ["STUB_FAIL"]))
    """
)


def line(frame_ms: float, **extra) -> str:
    payload = {"frame_ms": frame_ms, **extra}
    return json.dumps(payload)


class ProtocolTest(unittest.TestCase):
    def test_manifest_and_frames(self) -> None:
        text = "\n".join(
            [
                json.dumps({"build": "1.2.3", "gpu": "g", "driver": "d"}),
                line(16.0, frame=0, counters={"draw_calls": 4}),
                line(17.0, frame=1),
            ]
        )
        run = rb.parse_protocol(text)
        self.assertEqual(run.manifest["build"], "1.2.3")
        self.assertEqual(len(run.frames), 2)
        self.assertEqual(run.frames[0].counters["draw_calls"], 4)

    def test_comments_and_blank_lines_are_ignored(self) -> None:
        run = rb.parse_protocol("# log line\n\n" + line(16.0) + "\n")
        self.assertEqual(len(run.frames), 1)

    def test_broken_lines_are_named(self) -> None:
        with self.assertRaises(rb.BenchError) as caught:
            rb.parse_protocol("not json at all\n")
        self.assertIn("line 1", str(caught.exception))

    def test_non_positive_frame_time_is_refused(self) -> None:
        for value in ("0", "-1", '"16"'):
            with self.subTest(value=value):
                with self.assertRaises(rb.BenchError):
                    rb.parse_protocol(f'{{"frame_ms": {value}}}\n')

    def test_no_frames_is_an_error(self) -> None:
        with self.assertRaises(rb.BenchError):
            rb.parse_protocol(json.dumps({"build": "x"}) + "\n")


class AggregationTest(unittest.TestCase):
    def make_run(self, values: list[float]) -> rb.Run:
        return rb.parse_protocol("\n".join(line(value) for value in values) + "\n")

    def test_nearest_rank_percentiles(self) -> None:
        run = self.make_run([float(value) for value in range(1, 101)])
        self.assertEqual(run.percentile(0.50), 50.0)
        self.assertEqual(run.percentile(0.95), 95.0)
        self.assertEqual(run.percentile(1.0), 100.0)

    def test_single_frame(self) -> None:
        run = self.make_run([16.5])
        self.assertEqual(run.percentile(0.95), 16.5)

    def test_counters_take_the_maximum(self) -> None:
        # The worst frame is the interesting one: an average would hide a single 900-draw spike.
        run = rb.parse_protocol(
            "\n".join(
                [
                    line(16.0, counters={"draw_calls": 41}),
                    line(16.0, counters={"draw_calls": 900}),
                    line(16.0, counters={"draw_calls": 41, "vram_mb": 12}),
                ]
            )
        )
        self.assertEqual(run.counters(), {"draw_calls": 900.0, "vram_mb": 12.0})

    def test_non_numeric_counters_are_dropped_not_guessed(self) -> None:
        run = rb.parse_protocol(line(16.0, counters={"draw_calls": "41", "vram_mb": 8}) + "\n")
        self.assertEqual(run.counters(), {"vram_mb": 8.0})


class SelectionTest(unittest.TestCase):
    def test_median_p95_repeat_is_reported(self) -> None:
        runs = [
            rb.parse_protocol("\n".join(line(value) for value in values) + "\n")
            for values in (
                [10.0] * 20,
                [30.0] * 20,
                [20.0] * 20,
            )
        ]
        self.assertEqual(rb.median_p95(runs), 2)

    def test_single_repeat(self) -> None:
        run = rb.parse_protocol(line(10.0) + "\n")
        self.assertEqual(rb.median_p95([run]), 0)


class StubApplicationTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.stub = Path(self.tmp.name) / "stub.py"
        self.stub.write_text(STUB, encoding="utf-8")
        self.command = f'"{sys.executable}" "{self.stub}" --bench {{scene}} --frames {{frames}}'
        self.saved = dict(os.environ)

    def tearDown(self) -> None:
        os.environ.clear()
        os.environ.update(self.saved)

    def test_substitution_and_manifest(self) -> None:
        os.environ["STUB_FRAME_MS"] = "12"
        run = rb.run_once(self.command, "grid_1m", 5, 60)
        self.assertEqual(len(run.frames), 5)
        self.assertEqual(run.manifest["gpu"], "stub-gpu")

    def test_failure_discards_the_repeat(self) -> None:
        os.environ["STUB_FAIL"] = "3"
        with self.assertRaises(rb.BenchError) as caught:
            rb.run_once(self.command, "grid_1m", 3, 60)
        self.assertIn("exited with 3", str(caught.exception))
        self.assertIn("device lost", str(caught.exception))

    def test_timeout_is_reported_as_timeout(self) -> None:
        os.environ["STUB_SLEEP"] = "5"
        with self.assertRaises(rb.BenchError) as caught:
            rb.run_once(self.command, "grid_1m", 2, 0.5)
        self.assertIn("no result within", str(caught.exception))

    def test_missing_executable_is_named(self) -> None:
        with self.assertRaises(rb.BenchError) as caught:
            rb.run_once("/nonexistent/sculper {scene} {frames}", "grid_1m", 1, 10)
        self.assertIn("cannot start", str(caught.exception))

    def test_scene_result_shape(self) -> None:
        os.environ["STUB_FRAME_MS"] = "12"
        result = rb.bench_scene(self.command, "grid_1m", 10, 2, 120)
        self.assertEqual(result["scene"], "grid_1m")
        self.assertEqual(result["samples"], 2)
        self.assertEqual(len(result["runs"]), 2)
        self.assertEqual(result["counters"]["heap_allocations_per_frame"], 0.0)
        for key in ("p50", "p95", "max"):
            self.assertIn(key, result["frame_ms"])
        self.assertGreaterEqual(result["frame_ms"]["max"], result["frame_ms"]["p95"])

    def run_main(self, args: list[str]) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = rb.main(args)
        return code, out.getvalue(), err.getvalue()

    def test_end_to_end_writes_results_and_passes(self) -> None:
        os.environ["STUB_FRAME_MS"] = "12"
        out_dir = Path(self.tmp.name) / "results"
        code, output, err = self.run_main(
            [
                "--app", self.command, "--tier", "T0", "--scenes", "grid_1m",
                "--frames", "20", "--repeats", "2", "--out", str(out_dir), "--check",
            ]
        )
        self.assertEqual(code, 0, output + err)
        target = out_dir / "T0" / "grid_1m.json"
        self.assertTrue(target.is_file())
        written = json.loads(target.read_text(encoding="utf-8"))
        self.assertEqual(written["tier"], "T0")
        self.assertEqual(written["build"], "0.0.0+stub")
        # A result written now must be readable by the gate.
        verdicts = rb.check_budgets.compare(written, rb.check_budgets.load())
        self.assertTrue(verdicts)

    def test_over_ceiling_makes_the_run_fail(self) -> None:
        os.environ["STUB_FRAME_MS"] = "40"  # ceiling for frame.orbit.1m is 20 ms
        code, output, err = self.run_main(
            [
                "--app", self.command, "--tier", "T0", "--scenes", "grid_1m",
                "--frames", "10", "--repeats", "1", "--check",
            ]
        )
        self.assertEqual(code, 1)
        self.assertIn("FAIL", output)
        self.assertIn("over ceiling", output)

    def test_default_scenes_come_from_the_tier(self) -> None:
        self.assertIn("grid_1m", rb.budgets_for("T0"))
        os.environ["STUB_FRAME_MS"] = "12"
        code, output, err = self.run_main(
            ["--app", self.command, "--tier", "T0", "--frames", "2", "--repeats", "1"]
        )
        self.assertEqual(code, 0, output + err)
        self.assertIn("grid_1m", output)

    def test_unknown_tier_is_an_error(self) -> None:
        code, _, err = self.run_main(["--app", self.command, "--tier", "T9", "--frames", "1"])
        self.assertEqual(code, 2)
        self.assertIn("no budget defines a scene", err)

    def test_invalid_repeats_rejected_before_running(self) -> None:
        code, _, err = self.run_main(
            ["--app", self.command, "--tier", "T0", "--scenes", "grid_1m", "--repeats", "0"]
        )
        self.assertEqual(code, 2, err)
        self.assertIn("--repeats", err)


class CommandTest(unittest.TestCase):
    """What the application is actually told to do, and with what."""

    def test_scene_name_and_frames_are_substituted(self) -> None:
        argv = rb.command_argv("app --bench {scene} --frames {frames}", "grid_1m", 600, Path("/s"))
        self.assertEqual(argv, ["app", "--bench", "grid_1m", "--frames", "600"])

    def test_scene_path_is_substituted_before_the_bare_name(self) -> None:
        """`{scene_path}` contains `{scene}`; a naive order would produce `.../grid_1m.blend.blend`."""
        argv = rb.command_argv("app --open {scene_path} --name {scene}", "grid_1m", 1,
                               Path("/corpus"))
        self.assertEqual(argv, ["app", "--open", "/corpus/grid_1m.blend", "--name", "grid_1m"])

    def test_the_default_corpus_is_where_the_scenes_are_built(self) -> None:
        self.assertEqual(rb.SCENES, rb.ROOT / ".cache" / "scenes")
        self.assertEqual(rb.scene_path("city_5m", rb.SCENES).name, "city_5m.blend")


if __name__ == "__main__":
    unittest.main()
