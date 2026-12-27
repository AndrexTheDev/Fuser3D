#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare rendered images against their references with SSIM.

The compatibility contract (document 06) promises "SSIM >= 0.9999 for identical seeds" on the
image and video row. That promise needs a number, and the number needs a definition: SSIM over
the whole frame, luminance only, Gaussian window - the definition used here, written down because
"SSIM" alone is a family of metrics and two implementations that disagree by 0.0002 turn a gate
into an argument.

Why SSIM and not a byte comparison: GPUs rasterise identically in principle and differently in
practice - driver rounding, texture filtering, a different shader compiler. AA and filtering are
where the last hundredth of a percent lives, and a byte comparison would call every driver update
a regression.

Exit codes follow the release preflight's pattern, because CI has to distinguish them:

    0  every recorded image is within tolerance
    1  at least one image is out of tolerance, or unreadable
    3  nothing recorded yet (the GPU runner has not produced baselines)

Usage:
    python tools/bench/compare_images.py --record                 # write what exists now
    python tools/bench/compare_images.py                          # compare build output
    python tools/bench/compare_images.py --manifest bench/golden.yaml --render-dir build/golden
"""

from __future__ import annotations

import argparse
import sys
from dataclasses import dataclass
from pathlib import Path

import numpy as np
import yaml
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
MANIFEST = ROOT / "bench" / "golden.yaml"

# The contract's number, in one place.
DEFAULT_SSIM = 0.9999
# One 8-bit step of rounding on a handful of pixels is not a regression; a visible seam is.
DEFAULT_MAX_DELTA = 2.0

PENDING = 3


@dataclass(frozen=True)
class Entry:
    name: str
    reference: str
    ssim: float = DEFAULT_SSIM
    max_delta: float = DEFAULT_MAX_DELTA

    @property
    def reference_path(self) -> Path:
        return ROOT / self.reference


@dataclass(frozen=True)
class Comparison:
    name: str
    ssim: float
    max_delta: float
    differing: float
    required_ssim: float
    required_delta: float

    @property
    def ok(self) -> bool:
        return self.ssim >= self.required_ssim and self.max_delta <= self.required_delta

    @property
    def line(self) -> str:
        verdict = "ok  " if self.ok else "FAIL"
        return (
            f"{verdict} {self.name:28s} ssim {self.ssim:.6f} (>= {self.required_ssim}) "
            f"max delta {self.max_delta:.2f} (<= {self.required_delta}) "
            f"differing {self.differing * 100:.2f}%"
        )


def load(path: Path) -> np.ndarray:
    """An image as float RGB in 0..255, whatever its mode."""
    with Image.open(path) as image:
        return np.asarray(image.convert("RGB"), dtype=np.float64)


def luminance(image: np.ndarray) -> np.ndarray:
    """Rec. 709 luma; the gate compares light, not channel noise."""
    return image[..., 0] * 0.2126 + image[..., 1] * 0.7152 + image[..., 2] * 0.0722


def gaussian_kernel(size: int = 7, sigma: float = 1.5) -> np.ndarray:
    if size < 1 or size % 2 == 0:
        raise ValueError("window size must be odd and positive")
    offsets = np.arange(size, dtype=np.float64) - (size - 1) / 2
    kernel = np.exp(-(offsets**2) / (2 * sigma**2))
    return kernel / kernel.sum()


def _blur_axis(image: np.ndarray, kernel: np.ndarray, axis: int) -> np.ndarray:
    pad = len(kernel) // 2
    padding = [(pad, pad) if index == axis else (0, 0) for index in range(image.ndim)]
    padded = np.pad(image, padding, mode="reflect" if min(image.shape) > pad else "edge")
    windows = np.lib.stride_tricks.sliding_window_view(padded, len(kernel), axis=axis)
    return np.tensordot(windows, kernel, axes=([-1], [0]))


def blur(image: np.ndarray, kernel: np.ndarray) -> np.ndarray:
    """Separable Gaussian; same result as a 2-D convolution, one axis at a time."""
    return _blur_axis(_blur_axis(image, kernel, 0), kernel, 1)


def ssim(
    reference: np.ndarray,
    candidate: np.ndarray,
    *,
    kernel: np.ndarray | None = None,
    dynamic_range: float = 255.0,
    k1: float = 0.01,
    k2: float = 0.03,
) -> float:
    """Mean SSIM of two luminance images of identical shape."""
    if reference.shape != candidate.shape:
        raise ValueError(f"shape mismatch: {reference.shape} vs {candidate.shape}")
    kernel = gaussian_kernel() if kernel is None else kernel
    c1 = (k1 * dynamic_range) ** 2
    c2 = (k2 * dynamic_range) ** 2

    mu_reference = blur(reference, kernel)
    mu_candidate = blur(candidate, kernel)
    mu_reference_sq = mu_reference**2
    mu_candidate_sq = mu_candidate**2
    mu_product = mu_reference * mu_candidate

    variance_reference = blur(reference * reference, kernel) - mu_reference_sq
    variance_candidate = blur(candidate * candidate, kernel) - mu_candidate_sq
    covariance = blur(reference * candidate, kernel) - mu_product

    numerator = (2 * mu_product + c1) * (2 * covariance + c2)
    denominator = (mu_reference_sq + mu_candidate_sq + c1) * (
        variance_reference + variance_candidate + c2
    )
    return float(np.mean(numerator / denominator))


def compare(
    reference: np.ndarray, candidate: np.ndarray, name: str = "",
    required_ssim: float = DEFAULT_SSIM, required_delta: float = DEFAULT_MAX_DELTA,
) -> Comparison:
    if reference.shape != candidate.shape:
        raise ValueError(
            f"resolution changed for {name or 'image'}: "
            f"{reference.shape[1]}x{reference.shape[0]} vs "
            f"{candidate.shape[1]}x{candidate.shape[0]}"
        )
    difference = np.abs(reference - candidate)
    return Comparison(
        name=name,
        ssim=ssim(luminance(reference), luminance(candidate)),
        max_delta=float(difference.max()) if difference.size else 0.0,
        differing=float(np.mean(np.any(difference > DEFAULT_MAX_DELTA, axis=-1))),
        required_ssim=required_ssim,
        required_delta=required_delta,
    )


def load_manifest(path: Path = MANIFEST) -> list[Entry]:
    if not path.is_file():
        return []
    document = yaml.safe_load(path.read_text(encoding="utf-8")) or {}
    defaults = document.get("defaults") or {}
    return [
        Entry(
            name=item["name"],
            reference=item["reference"],
            ssim=float(item.get("ssim", defaults.get("ssim", DEFAULT_SSIM))),
            max_delta=float(item.get("max_delta", defaults.get("max_delta", DEFAULT_MAX_DELTA))),
        )
        for item in document.get("images") or []
    ]


def run(entries: list[Entry], render_dir: Path) -> tuple[list[Comparison], list[str]]:
    """Compare every entry; return the comparisons and the names that have no render yet."""
    comparisons: list[Comparison] = []
    pending: list[str] = []
    for entry in entries:
        candidate_path = render_dir / f"{entry.name}.png"
        if not candidate_path.is_file() or not entry.reference_path.is_file():
            pending.append(entry.name)
            continue
        comparisons.append(
            compare(
                load(entry.reference_path),
                load(candidate_path),
                entry.name,
                entry.ssim,
                entry.max_delta,
            )
        )
    return comparisons, pending


def record(entries: list[Entry], render_dir: Path) -> int:
    """Promote renders to references - deliberately manual, and deliberately loud."""
    written = 0
    for entry in entries:
        candidate_path = render_dir / f"{entry.name}.png"
        if not candidate_path.is_file():
            print(f"no render for {entry.name}: {candidate_path}")
            continue
        entry.reference_path.parent.mkdir(parents=True, exist_ok=True)
        entry.reference_path.write_bytes(candidate_path.read_bytes())
        print(f"recorded {entry.name} -> {entry.reference}")
        written += 1
    return 0 if written else 1


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--manifest", type=Path, default=MANIFEST)
    parser.add_argument("--render-dir", type=Path, default=ROOT / "build" / "golden")
    parser.add_argument("--record", action="store_true", help="copy renders over the references")
    arguments = parser.parse_args(argv)

    entries = load_manifest(arguments.manifest)
    if not entries:
        print(f"no golden images recorded ({arguments.manifest})")
        return PENDING
    if arguments.record:
        return record(entries, arguments.render_dir)

    comparisons, pending = run(entries, arguments.render_dir)
    for comparison in comparisons:
        print(comparison.line)
    for name in pending:
        print(f"pending {name}: no reference or no render yet")
    failures = [comparison for comparison in comparisons if not comparison.ok]
    if failures:
        print(f"\n{len(failures)} image(s) out of tolerance")
        return 1
    if pending:
        print(f"\n{len(pending)} image(s) pending - not a pass, not a failure")
        return PENDING
    print(f"\nall {len(comparisons)} image(s) within tolerance")
    return 0


if __name__ == "__main__":
    sys.exit(main())
