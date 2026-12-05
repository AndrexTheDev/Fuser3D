#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the Sculper wordmark from pinned Inter outlines.

Output: branding/wordmark/sculper-wordmark.svg and .png

The wordmark is "Sculp" in the primary text colour and "er" in the accent green: the
emphasis is on the tool, not on a version number (docs/05 §5). The letters are outlines
taken once from Inter SemiBold and pinned in `glyphs.json` - no font is embedded, no font
is required at render time, and the file renders identically on a machine without Inter.

Layout rules (all in code, all testable):
  * em = 1000 units, baseline at y = 0, y grows downwards in the output;
  * tracking -0.02 em, as specified for the wordmark;
  * the viewBox hugs the ink, with no optical padding - placement is the layout's job,
    not the asset's;
  * the two colours come from the token file, never from a literal.

Usage:
  python tools/branding/render_wordmark.py            # write SVG + PNG
  python tools/branding/render_wordmark.py --check    # CI gate
  python tools/branding/render_wordmark.py --metrics  # print layout numbers
"""

from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TOKENS = ROOT / "branding" / "theme" / "tokens.json"
GLYPHS = ROOT / "branding" / "wordmark" / "glyphs.json"
SVG_OUT = ROOT / "branding" / "wordmark" / "sculper-wordmark.svg"
PNG_OUT = ROOT / "branding" / "wordmark" / "sculper-wordmark.png"

EM = 1000.0           # output units per em
PADDING = 40.0        # optical padding around the ink, in output units (4 % of an em)
TRACKING_EM = -0.02   # letterspacing, from the brand specification
SPLIT = 5             # "Sculp" | "er"
PNG_WIDTH = 1600      # raster width in pixels
PNG_HEIGHT = None     # derived from the aspect ratio

NUMBER_RE = re.compile(r"-?\d+(?:\.\d+)?")
COMMAND_RE = re.compile(r"[MLQHVZmlqhvz]")


@dataclass(frozen=True)
class Glyph:
    char: str
    advance: float
    bbox: tuple[float, float, float, float] | None
    path: str


def load_glyphs(path: Path = GLYPHS) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def glyphs_of(data: dict) -> list[Glyph]:
    return [
        Glyph(
            char=entry["char"],
            advance=float(entry["advance"]),
            bbox=tuple(entry["bbox"]) if entry.get("bbox") else None,
            path=entry["path"],
        )
        for entry in data["glyphs"]
    ]


def load_colours() -> tuple[str, str]:
    tokens = json.loads(TOKENS.read_text(encoding="utf-8"))["color"]
    return tokens["text"]["primary"], tokens["accent"]["green"]


# --------------------------------------------------------------------------- #
# Path parsing and transformation
# --------------------------------------------------------------------------- #

def parse_path(data: str) -> list[tuple[str, list[float]]]:
    """Parse the subset SVGPathPen emits: M, L, H, V, Q, Z (absolute only).

    Anything else raises: a silently dropped command would silently drop a stroke of a
    letter, which is the kind of defect nobody notices in a screenshot.
    """
    commands: list[tuple[str, list[float]]] = []
    index = 0
    current: str | None = None
    while index < len(data):
        char = data[index]
        if COMMAND_RE.match(char):
            if char not in "MLQHVZ":
                raise ValueError(f"relative or unsupported path command {char!r}")
            current = char
            index += 1
            numbers = []
            while index < len(data) and not COMMAND_RE.match(data[index]):
                match = NUMBER_RE.match(data, index)
                if not match:
                    if data[index].isspace():
                        index += 1
                        continue
                    raise ValueError(f"unexpected {data[index]!r} in path")
                numbers.append(float(match.group()))
                index = match.end()
            commands.append((current, numbers))
        else:
            index += 1
    return commands


def _expand(commands: list[tuple[str, list[float]]]) -> list[tuple[str, list[tuple[float, float]]]]:
    """Normalise to absolute points: every command becomes a list of points."""
    out: list[tuple[str, list[tuple[float, float]]]] = []
    pen: tuple[float, float] = (0.0, 0.0)
    for command, numbers in commands:
        if command == "Z":
            out.append(("Z", []))
            continue
        step = {"M": 2, "L": 2, "H": 1, "V": 1, "Q": 4}[command]
        if len(numbers) % step != 0:
            raise ValueError(f"command {command} got {len(numbers)} numbers")
        points: list[tuple[float, float]] = []
        for offset in range(0, len(numbers), step):
            chunk = numbers[offset : offset + step]
            if command == "H":
                pen = (chunk[0], pen[1])
                points.append(pen)
            elif command == "V":
                pen = (pen[0], chunk[0])
                points.append(pen)
            elif command == "Q":
                points.append((chunk[0], chunk[1]))
                pen = (chunk[2], chunk[3])
                points.append(pen)
            else:
                pen = (chunk[0], chunk[1])
                points.append(pen)
        out.append((command, points))
    return out


def transform_for_mvg(commands: list[tuple[str, list[float]]], scale: float,
                      origin_x: float, origin_y: float) -> str:
    """Re-emit a glyph path with pixel coordinates for ImageMagick's MVG parser.

    Three normalisations, each learned the hard way:

    * MVG has no H/V command, and a multi-pair M is not reliably understood, so everything
      becomes absolute M/L;
    * quadratic curves are converted to cubics. MVG's Q handling produced stray strokes
      through the counters of "e" and clipped the "r";
    * coordinates are pre-transformed here instead of using MVG's translate/scale, which
      silently drew nothing.
    """
    def px(point: tuple[float, float]) -> str:
        x, y = point
        return f"{origin_x + x * scale:.2f},{origin_y - y * scale:.2f}"

    pieces: list[str] = []
    current = (0.0, 0.0)
    start = (0.0, 0.0)
    for command, points in _expand(commands):
        if command == "Z":
            pieces.append("Z")
            current = start
            continue
        if command == "Q":
            for index in range(0, len(points), 2):
                control, end = points[index], points[index + 1]
                c1 = (
                    current[0] + 2.0 / 3.0 * (control[0] - current[0]),
                    current[1] + 2.0 / 3.0 * (control[1] - current[1]),
                )
                c2 = (
                    end[0] + 2.0 / 3.0 * (control[0] - end[0]),
                    end[1] + 2.0 / 3.0 * (control[1] - end[1]),
                )
                pieces.append(f"C {px(c1)} {px(c2)} {px(end)}")
                current = end
            continue
        if command == "M":
            start = points[0]
            current = points[0]
            pieces.append(f"M {px(points[0])}")
            for point in points[1:]:
                pieces.append(f"L {px(point)}")
                current = point
            continue
        pieces.append("L " + " ".join(px(point) for point in points))
        current = points[-1]
    return " ".join(pieces)


# --------------------------------------------------------------------------- #
# Layout
# --------------------------------------------------------------------------- #

@dataclass(frozen=True)
class Layout:
    scale: float
    positions: list[float]          # x offset per glyph, in output units
    ink: tuple[float, float, float, float]  # xmin, ymin, xmax, ymax in output units


def layout(glyphs: list[Glyph], units_per_em: int, em: float = EM,
           tracking_em: float = TRACKING_EM) -> Layout:
    scale = em / units_per_em
    tracking = tracking_em * em
    positions: list[float] = []
    pen = 0.0
    for index, glyph in enumerate(glyphs):
        positions.append(pen)
        pen += glyph.advance * scale + (tracking if index < len(glyphs) - 1 else 0.0)

    xs_min, ys_min, xs_max, ys_max = [], [], [], []
    for glyph, offset in zip(glyphs, positions, strict=True):
        if glyph.bbox is None:
            continue
        xmin, ymin, xmax, ymax = glyph.bbox
        xs_min.append(offset + xmin * scale)
        xs_max.append(offset + xmax * scale)
        ys_min.append(-ymax * scale)
        ys_max.append(-ymin * scale)
    if not xs_min:
        raise ValueError("no glyph bounding boxes")
    return Layout(scale=scale, positions=positions,
                  ink=(min(xs_min), min(ys_min), max(xs_max), max(ys_max)))


def groups(glyphs: list[Glyph]) -> list[tuple[str, list[int]]]:
    """Index ranges per colour: the stem and the tool suffix."""
    indexes = list(range(len(glyphs)))
    return [("stem", indexes[:SPLIT]), ("suffix", indexes[SPLIT:])]


# --------------------------------------------------------------------------- #
# SVG
# --------------------------------------------------------------------------- #

def build_svg() -> str:
    data = load_glyphs()
    glyphs = glyphs_of(data)
    lay = layout(glyphs, data["font"]["units_per_em"])
    stem_colour, suffix_colour = load_colours()
    colours = {"stem": stem_colour, "suffix": suffix_colour}

    xmin, ymin, xmax, ymax = lay.ink
    xmin, ymin = xmin - PADDING, ymin - PADDING
    xmax, ymax = xmax + PADDING, ymax + PADDING
    width = xmax - xmin
    height = ymax - ymin

    lines = [
        '<svg xmlns="http://www.w3.org/2000/svg"'
        f' viewBox="{xmin:.2f} {ymin:.2f} {width:.2f} {height:.2f}"'
        f' width="{width / height * 200:.2f}" height="200"'
        ' role="img" aria-labelledby="title desc">',
        '  <title id="title">Sculper</title>',
        '  <desc id="desc">Wordmark: „Sculp" in the primary ink, „er" in the accent green.'
        " Outlines from Inter SemiBold (SIL OFL 1.1), pinned in glyphs.json. Generated by"
        " tools/branding/render_wordmark.py - do not edit.</desc>",
        '  <g id="wordmark">',
    ]
    for name, indexes in groups(glyphs):
        if not indexes:
            continue
        lines.append(f'    <g id="{name}" fill="{colours[name]}">')
        for index in indexes:
            glyph = glyphs[index]
            transform = f"translate({lay.positions[index]:.2f},0) scale({lay.scale:.9f},{-lay.scale:.9f})"
            lines.append(f'      <path d="{glyph.path}" transform="{transform}"/>')
        lines.append("    </g>")
    lines += ["  </g>", "</svg>", ""]
    return "\n".join(lines)


def draw_commands(size: tuple[int, int]) -> list[str]:
    data = load_glyphs()
    glyphs = glyphs_of(data)
    lay = layout(glyphs, data["font"]["units_per_em"])
    stem_colour, suffix_colour = load_colours()
    colours = {"stem": stem_colour, "suffix": suffix_colour}

    xmin, ymin = lay.ink[0] - PADDING, lay.ink[1] - PADDING
    width_units = (lay.ink[2] - lay.ink[0]) + 2 * PADDING
    px_per_unit = size[0] / width_units
    origin_x = -xmin * px_per_unit
    origin_y = -ymin * px_per_unit

    commands: list[str] = []
    for name, indexes in groups(glyphs):
        if not indexes:
            continue
        for index in indexes:
            glyph = glyphs[index]
            parsed = parse_path(glyph.path)
            path = transform_for_mvg(
                parsed,
                scale=lay.scale * px_per_unit,
                origin_x=origin_x + lay.positions[index] * px_per_unit,
                origin_y=origin_y,
            )
            commands.append(f'fill "{colours[name]}" stroke none path \'{path}\'')
    return commands


def render_png(path: Path, width: int = PNG_WIDTH, height: int | None = None) -> tuple[int, int]:
    convert = shutil.which("convert") or shutil.which("magick")
    if not convert:
        raise RuntimeError("ImageMagick (convert) not found; cannot rasterise the wordmark")
    data = load_glyphs()
    lay = layout(glyphs_of(data), data["font"]["units_per_em"])
    ink_w = (lay.ink[2] - lay.ink[0]) + 2 * PADDING
    ink_h = (lay.ink[3] - lay.ink[1]) + 2 * PADDING
    aspect = ink_h / ink_w
    if height is None:
        height = max(1, round(width * aspect))
    args = [convert, "-size", f"{width}x{height}", "xc:none",
            "-draw", " ".join(draw_commands((width, height))), str(path)]
    subprocess.run(args, check=True)
    return width, height


def display(path: Path) -> str:
    try:
        return path.relative_to(ROOT).as_posix()
    except ValueError:
        return str(path)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="render_wordmark", description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--metrics", action="store_true")
    args = parser.parse_args(argv)

    data = load_glyphs()
    glyphs = glyphs_of(data)
    lay = layout(glyphs, data["font"]["units_per_em"])

    if args.metrics:
        print(f"font      : {data['font']['family']} {data['font']['style']}, "
              f"{data['font']['units_per_em']} upm, license {data['font']['license']}")
        print(f"text      : {data['text']!r} split at {SPLIT}")
        print(f"scale     : {lay.scale:.6f} output units per font unit")
        print(f"advance   : {sum(g.advance for g in glyphs) * lay.scale:.2f} units "
              f"({TRACKING_EM:+.2f} em tracking)")
        print(f"ink box   : x {lay.ink[0]:.2f}..{lay.ink[2]:.2f}, y {lay.ink[1]:.2f}..{lay.ink[3]:.2f} "
              f"({lay.ink[2] - lay.ink[0]:.1f} x {lay.ink[3] - lay.ink[1]:.1f})")
        print(f"aspect    : {(lay.ink[2] - lay.ink[0]) / (lay.ink[3] - lay.ink[1]):.3f}:1")
        return 0

    svg = build_svg()

    if args.check:
        if not SVG_OUT.is_file():
            print(f"missing: {display(SVG_OUT)}", file=sys.stderr)
            return 1
        if SVG_OUT.read_text(encoding="utf-8") != svg:
            print(f"stale: {display(SVG_OUT)} (run render_wordmark.py)", file=sys.stderr)
            return 1
        if not PNG_OUT.is_file():
            print(f"missing: {display(PNG_OUT)}", file=sys.stderr)
            return 1
        if not (shutil.which("convert") or shutil.which("magick")):
            print("warning: ImageMagick not found, raster drift not verified", file=sys.stderr)
            print(f"wordmark vector up to date ({display(SVG_OUT)})")
            return 0
        import tempfile

        with tempfile.TemporaryDirectory() as tmpdir:
            fresh = Path(tmpdir) / "wordmark.png"
            render_png(fresh)
            drift = raster_drift(PNG_OUT, fresh)
            if drift > RASTER_LIMIT:
                print(
                    f"stale: {display(PNG_OUT)} differs from the generator by {drift:.1%} "
                    "(run render_wordmark.py)",
                    file=sys.stderr,
                )
                return 1
        print(f"wordmark up to date ({SVG_OUT.name}, {PNG_OUT.name}; drift {drift:.2%})")
        return 0

    SVG_OUT.parent.mkdir(parents=True, exist_ok=True)
    SVG_OUT.write_text(svg, encoding="utf-8")
    width, height = render_png(PNG_OUT)
    print(f"wrote {display(SVG_OUT)}")
    print(f"wrote {display(PNG_OUT)} ({width}x{height}, transparent)")
    return 0


RASTER_LIMIT = 0.01


def raster_drift(committed: Path, fresh: Path) -> float:
    convert = shutil.which("convert") or shutil.which("magick")
    if not convert:
        raise RuntimeError("ImageMagick not available")
    result = subprocess.run(
        # Flatten alpha first: comparing two transparent images with a difference
        # composite counts the transparent area as a difference and reports drift for two
        # byte-identical files.
        [convert, str(committed), str(fresh), "-background", "black",
         "-alpha", "remove", "-alpha", "off",
         "-compose", "difference", "-composite",
         "-colorspace", "gray", "-format", "%[fx:mean]", "info:"],
        check=True, capture_output=True, text=True,
    )
    return float(result.stdout.strip())


if __name__ == "__main__":
    raise SystemExit(main())
