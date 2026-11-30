#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Extract the outlined glyphs of the wordmark from Inter into a pinned data file.

Why outlines and not `<text font-family="Inter">`: a logo must render identically on a
machine that has never seen the font. Live text in a logo asset is a promise the archive
cannot keep.

Why a separate extraction step: reading fonts needs fontTools; building the SVG must not.
The extraction runs once (and again only when the typeface changes) and its output is
committed with provenance - package, version, file, SHA-256, licence. `render_wordmark.py`
then needs nothing but the JSON and the token file, so the CI gate stays dependency-free.

Licence: Inter is SIL OFL 1.1 (`licenses/OFL-1.1-Inter.txt`). Embedding outlines in a logo
is permitted; the licence text travels with the repository and the font is not sold.

Usage (needs `pip install fonttools brotli`):
  python tools/branding/extract_wordmark_glyphs.py --font /path/to/inter-600-normal.woff2 \
      --text Sculper --package-version 5.3.0
"""

from __future__ import annotations

import argparse
import hashlib
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
OUTPUT = ROOT / "branding" / "wordmark" / "glyphs.json"


def extract(font_path: Path, text: str) -> dict:
    try:
        import pathops
        from fontTools.pens.svgPathPen import SVGPathPen
        from fontTools.ttLib import TTFont
    except ImportError:  # pragma: no cover - dependency message
        raise SystemExit(
            "error: extraction needs fontTools and skia-pathops "
            "(pip install fonttools brotli skia-pathops)"
        )

    font = TTFont(str(font_path))
    upm = font["head"].unitsPerEm
    family = font["name"].getDebugName(1) or "?"
    style = font["name"].getDebugName(2) or "?"
    os2 = font.get("OS/2")
    cap_height = getattr(os2, "sCapHeight", None) if os2 else None
    cmap = font.getBestCmap()
    glyph_set = font.getGlyphSet()
    hmtx = font["hmtx"]
    glyf = font.get("glyf")

    glyphs = []
    for index, char in enumerate(text):
        codepoint = ord(char)
        if codepoint not in cmap:
            raise SystemExit(f"error: character {char!r} is not in the font")
        name = cmap[codepoint]
        advance, _lsb = hmtx[name]
        # Normalise the outline before writing it down.
        #
        # Inter (like many modern faces) stores counters as part of a single self-touching
        # contour - "e" is one 40-point path with a zero-width bridge into the counter.
        # Vector renderers with nonzero winding show a hole; a rasteriser using even-odd
        # fills the counter and paints a bar straight through the letter. Simplifying here
        # splits the contour into properly wound separate subpaths, so every renderer agrees.
        simplified = pathops.Path()
        glyph_set[name].draw(simplified.getPen())
        simplified.simplify(fix_winding=True, keep_starting_points=False)
        pen = SVGPathPen(glyph_set)
        simplified.draw(pen)
        path = pen.getCommands()
        bbox = None
        if glyf is not None and name in glyf:
            glyph = glyf[name]
            glyph.recalcBounds(glyf)
            bbox = [glyph.xMin, glyph.yMin, glyph.xMax, glyph.yMax]
        glyphs.append(
            {
                "char": char,
                "index": index,
                "glyph": name,
                "advance": advance,
                "bbox": bbox,
                "path": path,
            }
        )

    return {
        "schema": 0,
        "text": text,
        "font": {
            "family": family,
            "style": style,
            "units_per_em": upm,
            "cap_height": cap_height,
            "license": "OFL-1.1",
            "license_file": "licenses/OFL-1.1-Inter.txt",
            "source": {
                "package": "@fontsource/inter",
                "file": font_path.name,
                "sha256": hashlib.sha256(font_path.read_bytes()).hexdigest(),
                "bytes": font_path.stat().st_size,
            },
        },
        "glyphs": glyphs,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="extract_wordmark_glyphs", description=__doc__.splitlines()[0])
    parser.add_argument("--font", type=Path, required=True, help="TTF/WOFF/WOFF2 file")
    parser.add_argument("--text", default="Sculper")
    parser.add_argument("--package-version", default="")
    parser.add_argument("--output", type=Path, default=OUTPUT)
    args = parser.parse_args(argv)

    if not args.font.is_file():
        print(f"error: font not found: {args.font}", file=sys.stderr)
        return 2

    payload = extract(args.font, args.text)
    payload["schema"] = 1
    if args.package_version:
        payload["font"]["source"]["version"] = args.package_version

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")

    total = sum(len(g["path"]) for g in payload["glyphs"])
    print(
        f"wrote {args.output} ({len(payload['glyphs'])} glyphs, {total} path characters, "
        f"{payload['font']['family']} {payload['font']['style']} {payload['font']['units_per_em']} upm)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
