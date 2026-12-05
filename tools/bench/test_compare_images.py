# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the image gate: the metric first, then the manifest, then the exit codes."""

from __future__ import annotations

import io
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

# The offline CI job has no numpy and no Pillow; the job that installs the pinned toolchain does.
# Skipping with the reason beats importing a module that is not there and calling it a failure.
try:
    import numpy as np
    from PIL import Image

    import compare_images as gate  # noqa: E402

    PIXELS = True
    WHY = ""
except ImportError as error:  # pragma: no cover - exercised by the offline job
    PIXELS = False
    WHY = str(error)

requires_pixels = unittest.skipUnless(PIXELS, f"numpy/Pillow not installed ({WHY})")


def gradient(width: int = 64, height: int = 32, offset: int = 0) -> np.ndarray:
    """A smooth image; sharper than noise and cheap to compute SSIM on."""
    x = np.linspace(0, 255, width)
    y = np.linspace(0, 255, height)[:, None]
    base = (x[None, :] * 0.6 + y * 0.4 + offset).clip(0, 255)
    return np.stack([base, base, base], axis=-1)


def write_png(path: Path, image: np.ndarray) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    Image.fromarray(image.astype(np.uint8), mode="RGB").save(path)


@requires_pixels
class SsimTest(unittest.TestCase):
    def test_identical_images_score_one(self) -> None:
        image = gradient()
        self.assertAlmostEqual(gate.ssim(gate.luminance(image), gate.luminance(image)), 1.0,
                               places=9)

    def test_inverted_images_score_below_zero(self) -> None:
        # SSIM is bounded by 1 and negative for anticorrelated content; a metric that clamped
        # at zero would hide a channel swap.
        image = gradient()
        self.assertLess(gate.ssim(gate.luminance(image), gate.luminance(255 - image)), 0.0)

    def test_a_shift_is_a_regression_but_not_a_disaster(self) -> None:
        reference = gate.luminance(gradient())
        shifted = gate.luminance(gradient(offset=4))
        score = gate.ssim(reference, shifted)
        self.assertGreater(score, 0.5)
        self.assertLess(score, 1.0)

    def test_a_flat_image_does_not_divide_by_zero(self) -> None:
        flat = np.zeros((16, 16))
        self.assertAlmostEqual(gate.ssim(flat, flat), 1.0)

    def test_shape_mismatch_is_an_error_with_both_sizes(self) -> None:
        with self.assertRaises(ValueError) as raised:
            gate.ssim(np.zeros((4, 4)), np.zeros((4, 5)))
        self.assertIn("(4, 4)", str(raised.exception))

    def test_the_window_must_be_odd(self) -> None:
        with self.assertRaises(ValueError):
            gate.gaussian_kernel(4)

    def test_the_kernel_is_normalised(self) -> None:
        for size in (3, 7, 11):
            self.assertAlmostEqual(float(gate.gaussian_kernel(size).sum()), 1.0)

    def test_blurring_preserves_a_constant(self) -> None:
        image = np.full((12, 12), 7.0)
        blurred = gate.blur(image, gate.gaussian_kernel(7))
        self.assertTrue(np.allclose(blurred, 7.0))

    def test_tiny_images_do_not_crash(self) -> None:
        # Smaller than the window: padding has to fall back to something that is not "reflect".
        tiny = np.arange(4, dtype=np.float64).reshape(2, 2)
        self.assertTrue(np.isfinite(gate.ssim(tiny, tiny)))


@requires_pixels
class CompareTest(unittest.TestCase):
    def test_a_single_step_difference_is_fine(self) -> None:
        reference = gradient()
        candidate = reference.copy()
        candidate[0, 0, 0] += 1
        result = gate.compare(reference, candidate, "ui")
        self.assertTrue(result.ok)
        self.assertGreater(result.ssim, 0.9999)

    def test_a_visible_delta_fails_even_when_ssim_is_high(self) -> None:
        reference = gradient()
        candidate = reference.copy()
        candidate[:2, :2, :] = 0  # a small, very wrong patch
        result = gate.compare(reference, candidate, "ui")
        self.assertGreater(result.ssim, 0.99)
        self.assertFalse(result.ok, "max delta has to catch what the mean hides")

    def test_a_resolution_change_is_reported_with_both_sizes(self) -> None:
        with self.assertRaises(ValueError) as raised:
            gate.compare(gradient(32, 16), gradient(64, 32), "viewport")
        self.assertIn("32x16", str(raised.exception))

    def test_the_line_states_the_verdict_and_the_numbers(self) -> None:
        result = gate.compare(gradient(), gradient(), "viewport")
        self.assertTrue(result.line.startswith("ok"))
        self.assertIn("ssim 1.000000", result.line)
        self.assertIn("viewport", result.line)

    def test_a_failing_line_says_fail(self) -> None:
        result = gate.compare(gradient(), gradient() + 60, "viewport")
        self.assertTrue(result.line.startswith("FAIL"))

    def test_differing_counts_pixels_not_channels(self) -> None:
        reference = gradient()
        candidate = reference.copy()
        candidate[0, :, :] = 255  # a whole row, all three channels
        result = gate.compare(reference, candidate, "ui")
        self.assertAlmostEqual(result.differing, 1 / reference.shape[0], places=6)


@requires_pixels
class ManifestTest(unittest.TestCase):
    def _manifest(self, text: str) -> Path:
        path = Path(tempfile.mkdtemp(prefix="golden-")) / "golden.yaml"
        path.write_text(text, encoding="utf-8")
        return path

    def test_defaults_apply_to_every_entry(self) -> None:
        path = self._manifest(
            "version: 1\ndefaults:\n  ssim: 0.9999\n  max_delta: 2\n"
            "images:\n  - name: a\n    reference: bench/golden/a.png\n"
        )
        entries = gate.load_manifest(path)
        self.assertEqual(len(entries), 1)
        self.assertEqual(entries[0].ssim, 0.9999)
        self.assertEqual(entries[0].max_delta, 2.0)

    def test_an_entry_may_loosen_its_tolerance(self) -> None:
        path = self._manifest(
            "version: 1\ndefaults:\n  ssim: 0.9999\n"
            "images:\n  - name: scaled\n    reference: bench/golden/s.png\n    ssim: 0.99\n"
        )
        self.assertEqual(gate.load_manifest(path)[0].ssim, 0.99)

    def test_a_missing_manifest_is_an_empty_list(self) -> None:
        self.assertEqual(gate.load_manifest(Path("/nonexistent/golden.yaml")), [])

    def test_the_repository_manifest_is_valid_and_covers_scaling(self) -> None:
        entries = gate.load_manifest(gate.MANIFEST)
        self.assertGreaterEqual(len(entries), 8)
        names = {entry.name for entry in entries}
        self.assertIn("outliner-dense", names)
        self.assertTrue(all(entry.reference.startswith("bench/golden/") for entry in entries))


@requires_pixels
class RunTest(unittest.TestCase):
    def _entry(self, root: Path, name: str, ssim: float = 0.9999) -> gate.Entry:
        reference = root / "ref" / f"{name}.png"
        write_png(reference, gradient())
        return gate.Entry(name=name, reference=str(reference), ssim=ssim)

    def test_an_entry_without_a_render_is_pending_not_failing(self) -> None:
        root = Path(tempfile.mkdtemp(prefix="run-"))
        entry = self._entry(root, "viewport")
        comparisons, pending = gate.run([entry], root / "render")
        self.assertEqual(comparisons, [])
        self.assertEqual(pending, ["viewport"])

    def test_a_matching_render_is_compared(self) -> None:
        root = Path(tempfile.mkdtemp(prefix="run-"))
        entry = self._entry(root, "viewport")
        write_png(root / "render" / "viewport.png", gradient())
        comparisons, pending = gate.run([entry], root / "render")
        self.assertEqual(pending, [])
        self.assertTrue(comparisons[0].ok)


@requires_pixels
class CommandLineTest(unittest.TestCase):
    def _run(self, arguments: list[str]) -> tuple[int, str]:
        buffer = io.StringIO()
        with redirect_stdout(buffer):
            code = gate.main(arguments)
        return code, buffer.getvalue()

    def test_an_empty_manifest_is_pending(self) -> None:
        empty = Path(tempfile.mkdtemp(prefix="cli-")) / "none.yaml"
        code, output = self._run(["--manifest", str(empty)])
        self.assertEqual(code, gate.PENDING)
        self.assertIn("no golden images", output)

    def test_the_repository_manifest_reports_pending_today(self) -> None:
        # No GPU runner has produced baselines yet; the gate must not pretend otherwise.
        code, output = self._run(["--render-dir", str(Path(tempfile.mkdtemp(prefix="none-")))])
        self.assertEqual(code, gate.PENDING)
        self.assertIn("pending", output)

    def test_recording_without_renders_exits_one(self) -> None:
        code, output = self._run(
            ["--record", "--render-dir", str(Path(tempfile.mkdtemp(prefix="none-")))]
        )
        self.assertEqual(code, 1)
        self.assertIn("no render for", output)


if __name__ == "__main__":
    unittest.main()
