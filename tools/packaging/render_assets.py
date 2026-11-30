# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Render the MSIX tile assets from the logo geometry.

The Store wants seven images at fixed pixel sizes. Hand-exports drift and cannot be checked;
here they are generated from the same polygons as the logo, so a change to the mark reaches
the Start menu in the same commit as everything else.

The mark is drawn at a size proportional to the tile, then centred on the tile colour. Wide
tiles and the splash screen are wider than they are tall, so the mark follows the short side -
a mark scaled to the long side would touch the edges.
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "branding"))

import render_logo as rl  # noqa: E402  (path set up above)

import msix  # noqa: E402
from msix import ASSET_SIZES, IDENTITY_JSON, MSIX_DIR  # noqa: E402

ASSETS_DIR = MSIX_DIR / "Assets"

# Fraction of the short side the mark occupies. Tiles get a calm margin; the splash screen is
# a launch image, so it breathes more. Transparent icons (44 px) need a bigger mark or the
# glyph disappears at taskbar size.
MARK_FRACTION = {
    "StoreLogo": 0.80,
    "Square44x44Logo": 0.92,
    "Square150x150Logo": 0.68,
    "Wide310x150Logo": 0.68,
    "Square310x310Logo": 0.62,
    "SplashScreen": 0.55,
    "LockScreenLogo": 0.86,
}

# Tiles without a backdrop colour of their own. The Lock screen logo sits on the wallpaper, so
# it keeps transparency; everything else is a flat tile.
TRANSPARENT = {"LockScreenLogo"}


def png_size(path: Path) -> tuple[int, int] | None:
    """Same reader as the gate uses, so the check and the renderer cannot disagree."""
    return msix.png_size(path)


def renderer() -> str | None:
    """The ImageMagick executable, or None when it is not installed here.

    Module-level and injectable so the "cannot re-render here" path can be tested without
    uninstalling anything.
    """
    return shutil.which("convert") or shutil.which("magick")


def _convert() -> str:
    exe = renderer()
    if not exe:
        raise RuntimeError("ImageMagick (convert) not found; cannot render MSIX assets")
    return exe


def render_asset(name: str, path: Path) -> tuple[int, int]:
    width, height = ASSET_SIZES[name]
    short = min(width, height)
    mark = max(8, round(short * MARK_FRACTION[name]))
    background = rl.load_palette("color")["bg"]

    with tempfile.TemporaryDirectory() as tmp:
        layer = Path(tmp) / "mark.png"
        # The mark renderer already keeps its own 6 % margin, so the fraction above is the
        # visual weight on the tile, not the raw extent.
        rl.render_png(layer, mark, background=False)
        args = [_convert(), "-size", f"{width}x{height}", f"xc:none" if name in TRANSPARENT
                else f"xc:{background}"]
        args += [str(layer), "-gravity", "center", "-composite", str(path)]
        subprocess.run(args, check=True)
    return width, height


def build() -> list[Path]:
    config = json.loads(IDENTITY_JSON.read_text(encoding="utf-8"))
    ASSETS_DIR.mkdir(parents=True, exist_ok=True)
    written = []
    for name, filename in config["assets"]["files"].items():
        path = ASSETS_DIR / filename
        render_asset(name, path)
        written.append(path)
    return written


def check_sizes(config: dict) -> list[str]:
    """What can be verified without rendering: every asset is a real PNG of the required size."""
    problems: list[str] = []
    for name, filename in config["assets"]["files"].items():
        path = ASSETS_DIR / filename
        expected = ASSET_SIZES[name]
        if not path.is_file():
            problems.append(f"missing: {path.relative_to(msix.ROOT)}")
            continue
        size = png_size(path)
        if size is None:
            problems.append(f"unreadable: {filename}")
        elif size != expected:
            problems.append(f"{filename} is {size[0]}x{size[1]}, expected {expected[0]}x{expected[1]}")
    return problems


def check() -> int:
    config = json.loads(IDENTITY_JSON.read_text(encoding="utf-8"))
    if renderer() is None:
        # Without ImageMagick the drift cannot be measured - and a gate that crashes because a
        # runner lacks a tool teaches people to ignore it. Say what was verified and what was not,
        # and verify the part that needs nothing: the images are real PNGs at the required sizes.
        problems = check_sizes(config)
        for problem in problems:
            print(f"error: {problem}")
        if problems:
            return 1
        print(
            "warning: ImageMagick not found, asset re-render not verified "
            f"({len(config['assets']['files'])} images are real PNGs at the required sizes)"
        )
        return 0

    problems: list[str] = []
    worst = 0.0
    with tempfile.TemporaryDirectory() as tmp:
        for name, filename in config["assets"]["files"].items():
            committed = ASSETS_DIR / filename
            if not committed.is_file():
                problems.append(f"missing: {committed.relative_to(rl.ROOT)}")
                continue
            fresh = Path(tmp) / filename
            expected = render_asset(name, fresh)
            got = png_size(committed)
            if got is None:
                problems.append(f"unreadable: {committed.name}")
                continue
            if got != expected:
                problems.append(f"{committed.name} is {got[0]}x{got[1]}, expected {expected[0]}x{expected[1]}")
                continue
            drift = rl.raster_drift(committed, fresh)
            worst = max(worst, drift)
            if drift > rl.RASTER_DRIFT_LIMIT:
                problems.append(
                    f"stale: {committed.name} differs from the generator by {drift:.1%}"
                )
    if problems:
        for problem in problems:
            print(f"error: {problem}")
        return 1
    print(f"MSIX assets up to date ({len(config['assets']['files'])} images, drift {worst:.2%})")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="verify the committed PNGs")
    args = parser.parse_args(argv)
    if args.check:
        return check()
    for path in build():
        size = png_size(path)
        print(f"wrote {path.relative_to(rl.ROOT)}" + (f" ({size[0]}x{size[1]})" if size else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
