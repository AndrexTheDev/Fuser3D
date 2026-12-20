# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The vendored font, in the format the renderer actually reads.

`branding/wordmark/fonts/inter-latin-600-normal.woff2` is a WOFF2: Brotli-compressed, table-wise
rearranged, and unreadable to `sculper/shell/text/ttf_font.cc`, which parses bare TrueType. The
wordmark tooling only ever wanted outlines, so the compressed file was enough; the interface wants
glyph *bitmaps*, so the application needs a file it can open without a Brotli decoder — and adding a
compressor as a runtime dependency of a program whose claim is that it has none would be the wrong
trade for 41 KB.

So the decompression happens here, once, and its result is committed next to the source. The OFL
permits redistribution of the font; `licenses/OFL-1.1-Inter.txt` travels with the repository and
`provenance/third-party.md` names both files.

Two properties this script exists to preserve:

* **Reproducible.** `recalcTimestamp=False`, so the file is a function of the input and the
  `fontTools` version (pinned in `tools/toolchain/requirements.txt`) and of nothing else. `--check`
  regenerates in memory and compares bytes; a fontTools upgrade that changes the output is a red
  CI job, not a silent drift between the tree and the tool.
* **Described.** The output is pinned in `branding/wordmark/fonts/FONT.json` under `derived`, so the
  licence gate requires a provenance entry for it like any other foreign byte.

Usage:
  python3 tools/branding/woff2_to_ttf.py --check
  python3 tools/branding/woff2_to_ttf.py --write
"""

from __future__ import annotations

import argparse
import hashlib
import io
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FONTS = ROOT / "branding" / "wordmark" / "fonts"
MANIFEST = FONTS / "FONT.json"


def convert(source: Path) -> bytes:
    """The woff2 bytes in, the sfnt bytes out. No file written, so `--check` can compare in memory."""
    try:
        from fontTools.ttLib import TTFont
    except ImportError:  # pragma: no cover - the error text is the feature
        raise SystemExit(
            "fontTools is missing: python3 -m pip install -r tools/toolchain/requirements.txt"
        ) from None
    # Brotli is imported by fontTools' woff2 reader; name it explicitly so the failure is ours.
    try:
        import brotli  # noqa: F401
    except ImportError:  # pragma: no cover
        raise SystemExit("brotli is missing: it is what a woff2 file is compressed with") from None

    font = TTFont(io.BytesIO(source.read_bytes()), recalcTimestamp=False)
    font.flavor = None
    buffer = io.BytesIO()
    font.save(buffer)
    return buffer.getvalue()


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def derived_entry(manifest: dict, data: bytes, target: str) -> dict:
    """The `derived` row for FONT.json: same shape as the source row plus where it came from."""
    return {
        "file": target,
        "from": manifest["file"],
        "tool": "tools/branding/woff2_to_ttf.py",
        "bytes": len(data),
        "sha256": digest(data),
        "comment": "Decompressed for the renderer, which parses bare TrueType and has no Brotli.",
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--check", action="store_true", help="regenerate and compare with the committed file")
    group.add_argument("--write", action="store_true", help="regenerate and write the file and the manifest")
    parser.add_argument("--source", type=Path, default=None, help="override the woff2 input")
    parser.add_argument("--target", type=Path, default=None, help="override the ttf output")
    args = parser.parse_args(argv)

    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    source = args.source or FONTS / manifest["file"]
    target = args.target or FONTS / (Path(manifest["file"]).stem + ".ttf")
    if not source.is_file():
        print(f"missing source font {source}", file=sys.stderr)
        return 1

    data = convert(source)
    if args.write:
        target.write_bytes(data)
        manifest["derived"] = [derived_entry(manifest, data, target.name)]
        MANIFEST.write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        print(f"wrote {target.relative_to(ROOT)}: {len(data)} bytes, sha256 {digest(data)[:16]}")
        print(f"updated {MANIFEST.relative_to(ROOT)}")
        return 0

    if not target.is_file():
        print(f"the committed font is missing: {target.relative_to(ROOT)} (run --write)", file=sys.stderr)
        return 1
    committed = target.read_bytes()
    if committed != data:
        print(
            f"{target.relative_to(ROOT)} is not what this tool produces: "
            f"{len(committed)} bytes committed, {len(data)} generated, "
            f"sha256 {digest(committed)[:16]} vs {digest(data)[:16]} (run --write)",
            file=sys.stderr,
        )
        return 1
    entry = (manifest.get("derived") or [{}])[0]
    if entry.get("sha256") != digest(data) or entry.get("bytes") != len(data):
        print("FONT.json does not pin the committed font (run --write)", file=sys.stderr)
        return 1
    print(f"the vendored font converts to the committed {target.name}: {len(data)} bytes, identical")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
