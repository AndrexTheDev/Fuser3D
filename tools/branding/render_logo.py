#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate the Sculper mark as vector geometry, plus its raster derivatives.

Why a generator and not a hand-drawn file: the mark is used at 16 px (taskbar) and at
1024 px (store listing), in SVG, PNG and ICO, on light and dark backgrounds. Hand-editing
three artifacts guarantees they drift apart. Here the geometry exists once, in code, and
every artifact is derived from it. `--check` fails if a committed artifact no longer
matches the generator, so drift is caught in CI instead of in a release.

The mark: a quarried block with one piece struck out of its upper-right corner. The face
exposed by the strike is green ("this is where I work"), the block is dark stone, and a
single yellow point marks the chisel contact ("watch this"). No gradients, no text, no
filters - it must survive being 16 px wide.

Two variants: colour (identity) and monochrome (stamps, engraving, one-colour print). The
monochrome file is the same geometry with one ink and one tint of it, not a second design.

Usage:
  python tools/branding/render_logo.py            # write SVG, PNG and ICO
  python tools/branding/render_logo.py --check    # exit 1 if artifacts are stale
  python tools/branding/render_logo.py --print    # dump geometry (debugging)

Requires ImageMagick (`convert`) for the raster outputs; the SVG is written without any
external dependency, so `--check` works on a bare runner.
"""

from __future__ import annotations

import argparse
import json
import math
import shutil
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TOKENS = ROOT / "branding" / "theme" / "tokens.json"
SVG_OUT = ROOT / "branding" / "logo" / "sculper-mark.svg"
PNG_OUT = ROOT / "branding" / "logo" / "sculper-mark.png"
ICO_OUT = ROOT / "branding" / "logo" / "sculper-appicon.ico"
MONO_SVG_OUT = ROOT / "branding" / "logo" / "sculper-mark-mono.svg"
MONO_PNG_OUT = ROOT / "branding" / "logo" / "sculper-mark-mono.png"

# The monochrome variant exists for stamps, engraving, single-colour print and embossing,
# where "dark green on near-black" is not reproducible at all. It keeps the silhouette and
# the strike, drops the palette: one ink, one tint of that ink, one solid point.
MONO_INK_TINT = 0.45  # the cut face is the same ink at 45 %, not a second colour

# --- geometry ------------------------------------------------------------- #

# The strike: a 45 degree chamfer plane x + z = CUT_PLANE removes the upper-right edge.
# A chamfer instead of a notch keeps the cube silhouette (which is what makes the mark
# readable at 16 px) while still showing a surface that was cut, not modelled.
CUT_PLANE = 1.78

# Isometric projection. cos(30) and sin(30) keep the block on a true 30 degree axis, which
# is what makes it read as a 3D object rather than a flat hexagon.
COS30 = math.cos(math.radians(30.0))
SIN30 = math.sin(math.radians(30.0))


@dataclass(frozen=True)
class Face:
    """A visible polygon of the notched block, in model space."""

    name: str
    points: tuple[tuple[float, float, float], ...]
    role: str  # "stone" | "stone_light" | "stone_dark" | "cut_face"

    @property
    def depth(self) -> float:
        """Painter's-algorithm key: larger x+y+z is nearer the camera (view dir 1,1,1)."""
        return sum(sum(p) for p in self.points) / len(self.points)


# Where the chamfer meets the top face and where it meets the right face.
def chamfer_span(plane: float = CUT_PLANE) -> tuple[float, float]:
    """Returns (x at z=1, z at x=1) for the chamfer plane x + z = plane."""
    return (plane - 1.0, plane - 1.0)


def model_faces() -> list[Face]:
    a, c = CUT_PLANE - 1.0, CUT_PLANE - 1.0   # a: x where the chamfer leaves the top
    return [
        # left face (y = 1): a rectangle whose upper-right corner is chamfered away
        Face(
            "left",
            ((0, 1, 0), (1, 1, 0), (1, 1, c), (a, 1, 1), (0, 1, 1)),
            "stone_dark",
        ),
        # right face (x = 1): only below the chamfer
        Face("right", ((1, 0, 0), (1, 1, 0), (1, 1, c), (1, 0, c)), "stone"),
        # top face (z = 1): only left of the chamfer
        Face("top", ((0, 0, 1), (a, 0, 1), (a, 1, 1), (0, 1, 1)), "stone_light"),
        # the surface the strike exposed - the only green face of the block
        Face("cut", ((a, 0, 1), (a, 1, 1), (1, 1, c), (1, 0, c)), "cut_face"),
    ]


def project(point: tuple[float, float, float]) -> tuple[float, float]:
    """Isometric projection to a normalised square; y grows downwards on screen."""
    x, y, z = point
    return (
        (x - y) * COS30,
        (x + y) * SIN30 - z,
    )


def project_all(faces: list[Face]) -> list[tuple[Face, list[tuple[float, float]]]]:
    """Project, centre on the silhouette and normalise to the unit square."""
    projected = [(face, [project(p) for p in face.points]) for face in faces]
    xs = [px for _, pts in projected for px, _ in pts]
    ys = [py for _, pts in projected for _, py in pts]
    min_x, max_x = min(xs), max(xs)
    min_y, max_y = min(ys), max(ys)
    span = max(max_x - min_x, max_y - min_y)
    out = []
    for face, pts in projected:
        centred = [
            (
                (px - (min_x + max_x) / 2.0) / span + 0.5,
                (py - (min_y + max_y) / 2.0) / span + 0.5,
            )
            for px, py in pts
        ]
        out.append((face, centred))
    out.sort(key=lambda item: item[0].depth)
    return out


# The chisel contact sits on the strike line - the edge where the chamfer meets the top
# face - halfway along the block. On the edge, not on a face: that is where the tool hit.
# On the chamfer surface, slightly inside the band (not on its edge): the point must be
# surrounded by the cut face, otherwise half of it gets swallowed by the top face in the
# monochrome variant, where ink on ink is invisible.
YELLOW_POINT_MODEL = (CUT_PLANE - 0.90, 0.5, CUT_PLANE - 0.88)


def solid_vertices() -> list[tuple[float, float, float]]:
    """All corners of the chamfered block. The solid is convex, so its silhouette is the
    convex hull of these points - which is what the tiny sizes need."""
    a = CUT_PLANE - 1.0
    verts = [
        (x, y, z)
        for x in (0.0, 1.0)
        for y in (0.0, 1.0)
        for z in (0.0, 1.0)
    ]
    # The chamfer removes the two top-right corners; their replacement edge is (a,*,1)-(1,*,c).
    c = a
    verts = [v for v in verts if not (v[0] > a and v[2] > c)]
    verts += [(a, 0.0, 1.0), (a, 1.0, 1.0), (1.0, 0.0, c), (1.0, 1.0, c)]
    return verts


def _convex_hull(points: list[tuple[float, float]]) -> list[tuple[float, float]]:
    """Andrew's monotone chain. Returns the hull counter-clockwise."""
    pts = sorted(set(points))
    if len(pts) <= 2:
        return pts

    def cross(o, a, b):
        return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0])

    lower: list[tuple[float, float]] = []
    for p in pts:
        while len(lower) >= 2 and cross(lower[-2], lower[-1], p) <= 0:
            lower.pop()
        lower.append(p)
    upper: list[tuple[float, float]] = []
    for p in reversed(pts):
        while len(upper) >= 2 and cross(upper[-2], upper[-1], p) <= 0:
            upper.pop()
        upper.append(p)
    return lower[:-1] + upper[:-1]


def silhouette(faces: list[Face]) -> list[tuple[float, float]]:
    """Outer outline in normalised coordinates, using the same frame as project_all()."""
    projected = [project(p) for poly in (f.points for f in faces) for p in poly]
    projected += [project(v) for v in solid_vertices()]
    xs = [x for x, _ in projected]
    ys = [y for _, y in projected]
    min_x, max_x, min_y, max_y = min(xs), max(xs), min(ys), max(ys)
    span = max(max_x - min_x, max_y - min_y)
    hull = _convex_hull([project(v) for v in solid_vertices()])
    return [
        ((x - (min_x + max_x) / 2.0) / span + 0.5, (y - (min_y + max_y) / 2.0) / span + 0.5)
        for x, y in hull
    ]


def yellow_point(faces: list[Face]) -> tuple[float, float]:
    """Where the chisel touched: the front corner of the notch, projected with the rest."""
    # Reuse the same normalisation as project_all() by injecting the point into the hull.
    projected = [(face.points) for face in faces]
    xs = [project(p)[0] for poly in projected for p in poly]
    ys = [project(p)[1] for poly in projected for p in poly]
    min_x, max_x, min_y, max_y = min(xs), max(xs), min(ys), max(ys)
    span = max(max_x - min_x, max_y - min_y)
    px, py = project(YELLOW_POINT_MODEL)
    return (
        (px - (min_x + max_x) / 2.0) / span + 0.5,
        (py - (min_y + max_y) / 2.0) / span + 0.5,
    )


# --- palette -------------------------------------------------------------- #

def load_palette(variant: str = "color") -> dict[str, str]:
    """Colours for one variant. Every hex value is read from the token file.

    variant="mono": one ink (the canvas colour, which is also the darkest value in the
    palette) plus a 45 % tint of it for the cut face. Not a second colour - the same ink
    with alpha - so a single-colour print process reproduces it exactly.
    """
    if variant not in ("color", "mono"):
        raise ValueError(f"unknown variant: {variant}")

    tokens = json.loads(TOKENS.read_text(encoding="utf-8"))
    color = tokens["color"]

    if variant == "mono":
        ink = color["bg"]["base"]
        raw = ink.lstrip("#")
        # rgba() instead of #RRGGBBAA: ImageMagick < 7 silently drops 8-digit hex alpha,
        # which would turn the tint into a solid second colour without any error.
        # No spaces: the same string is handed to ImageMagick's MVG parser, which splits on
        # whitespace and silently produces wrong fills (a solid second colour) if you add any.
        tint = (
            f"rgba({int(raw[0:2], 16)},{int(raw[2:4], 16)},{int(raw[4:6], 16)},"
            f"{MONO_INK_TINT})"
        )
        return {
            "stone_light": ink,
            "stone": ink,
            "stone_dark": ink,
            "cut_face": tint,
            "cut_shelf": tint,
            "cut_face_tiny": tint,
            "point": ink,
            "bg": color["bg"]["base"],
            "frame": color["border"]["subtle"],
        }

    return {
        "stone_light": color["border"]["strong"],
        "stone": color["border"]["default"],
        "stone_dark": color["bg"]["hover"],
        "cut_face": color["accent"]["green-press"],
        # Small-size variants flip the block to green: on a dark background a dark block
        # at 16 px is a smudge, a green one is a mark.
        "cut_shelf": color["accent"]["green-dim"],
        "cut_face_tiny": color["accent"]["green"],
        "point": color["accent"]["yellow"],
        "bg": color["bg"]["base"],
        "frame": color["border"]["subtle"],
    }


# --- SVG ------------------------------------------------------------------ #

def build_svg(variant: str = "color") -> str:
    palette = load_palette(variant)
    size = 512
    margin = 0.06  # of the canvas, per side
    inner = 1.0 - 2 * margin
    faces = model_faces()
    shapes = project_all(faces)
    px, py = yellow_point(faces)

    def to_svg(pt: tuple[float, float]) -> str:
        x = (margin + pt[0] * inner) * size
        y = (margin + pt[1] * inner) * size
        return f"{x:.2f},{y:.2f}"

    lines = [
        '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512" width="512" height="512"',
        '     role="img" aria-labelledby="title desc">',
        f'  <title id="title">Sculper{" (monochrome)" if variant == "mono" else ""}</title>',
        '  <desc id="desc">A dark quarried block with one piece struck out of its upper-right',
        '    corner; the freshly cut faces are green, a single yellow point marks the chisel',
        '    contact. Generated by tools/branding/render_logo.py - do not edit.</desc>',
        f'  <g id="mark" data-variant="{variant}">',
    ]
    for face, pts in shapes:
        points = " ".join(to_svg(pt) for pt in pts)
        lines.append(f'    <polygon id="{face.name}" fill="{palette[face.role]}" points="{points}"/>')
    dot_x = (margin + px * inner) * size
    dot_y = (margin + py * inner) * size
    r = 0.042 * size
    lines.append(
        f'    <circle id="chisel-point" cx="{dot_x:.2f}" cy="{dot_y:.2f}" r="{r:.2f}"'
        f' fill="{palette["point"]}"/>'
    )
    lines += ["  </g>", "</svg>", ""]
    return "\n".join(lines)


# --- raster --------------------------------------------------------------- #

def draw_commands(size: int, *, background: bool, variant: str = "color") -> list[str]:
    """ImageMagick -draw statements for one raster size, in painter order."""
    palette = load_palette(variant)
    margin = 0.06 if not background else 0.12
    inner = 1.0 - 2 * margin
    faces = model_faces()
    shapes = project_all(faces)
    px, py = yellow_point(faces)

    def to_px(pt: tuple[float, float]) -> tuple[float, float]:
        return ((margin + pt[0] * inner) * size, (margin + pt[1] * inner) * size)

    # Below 40 px the three stone faces collapse into mush: at 16 px the viewer sees one
    # blob. So the small sizes switch to a two-value picture - the block as one mid-green
    # silhouette, the cut as one bright band, the contact as one dot. This is the kind of
    # decision that belongs in code, where the rendered size is known, instead of four
    # hand-exported variants that drift apart.
    tiny = size < 40
    if tiny:
        margin = 0.09  # the simplified mark carries less detail, so it may fill the tile
    cmds: list[str] = []
    if background:
        radius = 0.22 * size
        cmds.append(
            f'fill "{palette["bg"]}" stroke "{palette["frame"]}" stroke-width "{size * 0.02:.2f}" '
            f'roundrectangle 0,0 {size - 1},{size - 1} {radius:.2f},{radius:.2f}'
        )
    if tiny:
        outline = " ".join(f"{x:.2f},{y:.2f}" for x, y in (to_px(p) for p in silhouette(faces)))
        cmds.append(f'fill "{palette["cut_shelf"]}" stroke none polygon {outline}')
    for face, pts in shapes:
        coords = " ".join(f"{x:.2f},{y:.2f}" for x, y in (to_px(p) for p in pts))
        if tiny:
            if face.role != "cut_face":
                continue
            cmds.append(f'fill "{palette["cut_face_tiny"]}" stroke none polygon {coords}')
            continue
        cmds.append(f'fill "{palette[face.role]}" stroke none polygon {coords}')
    dot_x, dot_y = to_px((px, py))
    radius = 0.042 * size if not tiny else 0.085 * size
    cmds.append(
        f'fill "{palette["point"]}" stroke none circle {dot_x:.2f},{dot_y:.2f} '
        f'{dot_x + radius:.2f},{dot_y:.2f}'
    )
    return cmds


def render_png(path: Path, size: int, *, background: bool, variant: str = "color") -> None:
    convert = shutil.which("convert") or shutil.which("magick")
    if not convert:
        raise RuntimeError("ImageMagick (convert) not found; cannot rasterise the mark")
    args = [convert, "-size", f"{size}x{size}", "xc:none"]
    args += ["-draw", " ".join(draw_commands(size, background=background, variant=variant))]
    args += [str(path)]
    subprocess.run(args, check=True)


ICO_SIZES = (16, 24, 32, 48, 64, 128, 256)

# Raster comparison is not byte-exact on purpose: antialiasing differs between ImageMagick
# builds and platforms. After flattening alpha the same generator run scores 0.00 %, a
# changed design scores ~5 %, so 1 % separates renderer noise from a real edit.
RASTER_DRIFT_LIMIT = 0.01


def raster_drift(committed: Path, fresh: Path) -> float:
    """Mean absolute channel difference in [0, 1] between two images of equal size."""
    convert = shutil.which("convert") or shutil.which("magick")
    if not convert:
        raise RuntimeError("ImageMagick not available")
    result = subprocess.run(
        [
            convert,
            str(committed),
            str(fresh),
            # Flatten alpha first: a difference composite over two transparent images
            # counts the transparent area and reports drift for byte-identical files.
            "-background", "black",
            "-alpha", "remove",
            "-alpha", "off",
            "-compose", "difference",
            "-composite",
            "-colorspace", "gray",
            "-format", "%[fx:mean]",
            "info:",
        ],
        check=True,
        capture_output=True,
        text=True,
    )
    return float(result.stdout.strip())


def write_ico(tmpdir: Path) -> None:
    convert = shutil.which("convert") or shutil.which("magick")
    if not convert:
        raise RuntimeError("ImageMagick (convert) not found; cannot build the icon")
    frames = []
    for size in ICO_SIZES:
        frame = tmpdir / f"icon-{size}.png"
        render_png(frame, size, background=True)
        frames.append(str(frame))
    subprocess.run([convert, *frames, str(ICO_OUT)], check=True)


def display(path: Path) -> str:
    """Path as shown to the user: relative to the repo when possible, absolute otherwise.

    `Path.relative_to` raises for paths outside the repository; a message helper must not
    be the thing that crashes a CI gate.
    """
    try:
        return path.relative_to(ROOT).as_posix()
    except ValueError:
        return str(path)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="render_logo", description="Generate the Sculper mark.")
    parser.add_argument("--check", action="store_true", help="fail if artifacts are stale")
    parser.add_argument("--print", dest="dump", action="store_true", help="print geometry")
    args = parser.parse_args(argv)

    svg = build_svg("color")
    mono_svg = build_svg("mono")

    if args.dump:
        print(svg)
        for face in model_faces():
            print(f"{face.name:<16} depth={face.depth:.3f} role={face.role}")
        return 0

    if args.check:
        for path, expected in ((SVG_OUT, svg), (MONO_SVG_OUT, mono_svg)):
            if not path.is_file():
                print(f"missing: {display(path)}", file=sys.stderr)
                return 1
            if path.read_text(encoding="utf-8") != expected:
                print(f"stale: {display(path)} (run render_logo.py)", file=sys.stderr)
                return 1
        if not PNG_OUT.is_file() or not ICO_OUT.is_file() or not MONO_PNG_OUT.is_file():
            print("missing raster artifacts (run render_logo.py)", file=sys.stderr)
            return 1

        if not (shutil.which("convert") or shutil.which("magick")):
            print("warning: ImageMagick not found, raster drift not verified", file=sys.stderr)
            print(f"logo vector up to date ({display(SVG_OUT)})")
            return 0

        with tempfile.TemporaryDirectory() as tmpdir:
            tmp = Path(tmpdir)
            fresh_png = tmp / "mark.png"
            render_png(fresh_png, 512, background=False)
            drift = raster_drift(PNG_OUT, fresh_png)
            if drift > RASTER_DRIFT_LIMIT:
                print(
                    f"stale: {display(PNG_OUT)} differs from the generator by {drift:.1%} "
                    "(run render_logo.py)",
                    file=sys.stderr,
                )
                return 1

            fresh_mono = tmp / "mark-mono.png"
            render_png(fresh_mono, 512, background=False, variant="mono")
            mono_drift = raster_drift(MONO_PNG_OUT, fresh_mono)
            if mono_drift > RASTER_DRIFT_LIMIT:
                print(
                    f"stale: {display(MONO_PNG_OUT)} differs from the generator by "
                    f"{mono_drift:.1%} (run render_logo.py)",
                    file=sys.stderr,
                )
                return 1

            worst = 0.0
            # Looked up once, and the guard above already returned when it is missing: hoisting it
            # says so, instead of leaving a second failure mode in the loop.
            convert = shutil.which("convert") or shutil.which("magick")
            assert convert is not None, "the ImageMagick guard above returns when it is missing"
            for size in (16, 48, 256):
                frame = tmp / f"icon-{size}.png"
                render_png(frame, size, background=True)
                extracted = tmp / f"committed-{size}.png"
                subprocess.run(
                    [convert, f"{ICO_OUT}[{ICO_SIZES.index(size)}]", str(extracted)], check=True
                )
                worst = max(worst, raster_drift(extracted, frame))
            if worst > RASTER_DRIFT_LIMIT:
                print(
                    f"stale: {display(ICO_OUT)} differs from the generator by {worst:.1%} "
                    "(run render_logo.py)",
                    file=sys.stderr,
                )
                return 1

        print(
            f"logo artifacts up to date ({SVG_OUT.name}, {MONO_SVG_OUT.name}, {PNG_OUT.name}, "
            f"{MONO_PNG_OUT.name}, {ICO_OUT.name}; raster drift "
            f"{max(drift, mono_drift, worst):.2%} <= {RASTER_DRIFT_LIMIT:.0%})"
        )
        return 0

    SVG_OUT.parent.mkdir(parents=True, exist_ok=True)
    SVG_OUT.write_text(svg, encoding="utf-8")
    MONO_SVG_OUT.write_text(mono_svg, encoding="utf-8")
    render_png(PNG_OUT, 512, background=False)
    render_png(MONO_PNG_OUT, 512, background=False, variant="mono")
    with tempfile.TemporaryDirectory() as tmpdir:
        # Not `tmp`: that name is the `Path` the check branch uses for its frames, and binding a
        # `str` to it here is exactly the sort of quiet shadowing this check found.
        write_ico(Path(tmpdir))
    print(f"wrote {display(SVG_OUT)}")
    print(f"wrote {display(MONO_SVG_OUT)}")
    print(f"wrote {display(PNG_OUT)} (512x512, transparent)")
    print(f"wrote {display(MONO_PNG_OUT)} (512x512, transparent, one ink)")
    print(f"wrote {display(ICO_OUT)} ({', '.join(str(s) for s in ICO_SIZES)} px)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
