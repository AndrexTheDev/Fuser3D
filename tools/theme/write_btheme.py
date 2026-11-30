#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Write the Sculper Dark theme into the byte layout of Blender's `bTheme`.

`map_btheme.py` proves that every token points at a field that exists. This tool takes the next
step and produces the actual bytes: a 15.576-byte image of `bTheme` with every mapped colour at
the offset a compiler measured (`sdna/layout-theme-5.2.5-lp64.json`), and the theme name in the
`name` field.

  branding/theme/dist/btheme.bin    the bytes, exactly sizeof(bTheme)
  branding/theme/dist/btheme.json   what is in them: path, offset, RGBA, hash

Why the offsets come from the compiler and not from arithmetic: `tui.wcol_regular.outline` is
not at a round number, it is wherever gcc put it after alignment and padding. Writing colours
"near enough" produces a theme that loads and corrupts a neighbouring field - the failure mode
is a toolbar in the wrong colour three screens away, not an error message.

What this deliberately does not do yet: wrap the bytes in a `.blend` container. The container
(header, `BHead64` chain, `DNA1` block) is only verifiable against a real file, and a container
written by our own writer would prove nothing but self-consistency. The payload is the part that
can be checked today, byte for byte.

Usage
    write_btheme.py            # regenerate the image
    write_btheme.py --check    # CI: committed image == freshly built image
    write_btheme.py --verify   # decode the committed image and compare with the tokens
"""

from __future__ import annotations

import argparse
import hashlib
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

ROOT = Path(__file__).resolve().parents[2]

import map_btheme as mapping_mod  # noqa: E402  (same directory)
sys.path.insert(0, str(ROOT / "tools" / "compat"))
import sdna_layout  # noqa: E402  (the offset authority)

LAYOUT = ROOT / "sdna" / "layout-theme-5.2.5-lp64.json"
TOKENS = ROOT / "branding" / "theme" / "tokens.json"
MAP = ROOT / "branding" / "theme" / "btheme-map.json"
DIST = ROOT / "branding" / "theme" / "dist"
BIN_OUT = DIST / "btheme.bin"
JSON_OUT = DIST / "btheme.json"

THEME_NAME = "Sculper Dark"
NAME_FIELD = "name"


def display(path: Path) -> str:
    """Repository-relative when possible; a temp path must not crash an error message."""
    try:
        return str(path.relative_to(ROOT))
    except ValueError:
        return str(path)


class WriteError(RuntimeError):
    """The theme cannot be written as asked; the message says why."""


def load_layout(path: Path = LAYOUT) -> dict:
    if not path.is_file():
        raise WriteError(f"{path} is missing; run tools/compat/sdna_layout.py")
    return json.loads(path.read_text(encoding="utf-8"))


def load_inputs() -> tuple[dict[str, tuple[int, int, int, int]], dict, dict]:
    tokens, mapping, _spec = mapping_mod.load_inputs()
    assignments = mapping_mod.assignments(tokens, mapping)
    return tokens, mapping, dict(assignments)


def field_for(layout: dict, path: str) -> dict:
    try:
        chain = sdna_layout.resolve_path(layout, path)
    except sdna_layout.LayoutError as error:
        raise WriteError(str(error)) from error
    field = chain[-1]
    if field.get("pointer"):
        raise WriteError(f"{path} is a pointer, not an inline field")
    # absolute_offset, not offset: the latter is relative to the parent struct, and writing at
    # a relative offset would land inside whatever happens to sit there.
    return {**field, "offset": field["absolute_offset"], "path": path}


def build_image(layout: dict | None = None) -> tuple[bytes, dict]:
    """Return the bTheme image and a description of what was written where."""
    layout = layout or load_layout()
    _, mapping, colours = load_inputs()
    btheme = layout["structs"]["bTheme"]
    image = bytearray(btheme["size"])

    name_field = next(
        (f for f in btheme["fields"] if f["name"] == NAME_FIELD), None
    )
    if name_field is None:
        raise WriteError("bTheme has no name field; the layout reference is not what was measured")
    encoded = THEME_NAME.encode("utf-8")
    if len(encoded) >= name_field["size"]:
        raise WriteError(
            f"theme name {THEME_NAME!r} does not fit in the {name_field['size']} byte name field"
        )
    image[name_field["offset"]:name_field["offset"] + len(encoded)] = encoded

    written: list[dict] = [
        {
            "path": NAME_FIELD,
            "offset": name_field["offset"],
            "size": name_field["size"],
            "kind": "string",
            "value": THEME_NAME,
        }
    ]
    for path in sorted(colours):
        field = field_for(layout, path)
        rgba = colours[path]
        if field["size"] != 4:
            raise WriteError(f"{path} is {field['size']} bytes, expected an RGBA colour")
        if field["type"] not in ("unsigned char", "char"):
            raise WriteError(f"{path} is {field['type']!r}, expected a byte array")
        start = field["offset"]
        image[start:start + 4] = bytes(rgba)
        written.append(
            {
                "path": path,
                "offset": start,
                "size": field["size"],
                "kind": "rgba",
                "value": list(rgba),
            }
        )

    written.sort(key=lambda entry: (entry["offset"], entry["path"]))
    _assert_no_overlap(written)
    description = {
        "schema": 1,
        "theme_name": THEME_NAME,
        "struct": "bTheme",
        "size": btheme["size"],
        "layout": {
            "file": str(LAYOUT.relative_to(ROOT)),
            "sha256": hashlib.sha256(LAYOUT.read_bytes()).hexdigest(),
        },
        "mapping": {
            "file": str(MAP.relative_to(ROOT)),
            "sha256": hashlib.sha256(MAP.read_bytes()).hexdigest(),
            "entries": len(mapping["entries"]),
            "required": len(mapping["required"]),
        },
        "image_sha256": hashlib.sha256(bytes(image)).hexdigest(),
        "fields": written,
    }
    return bytes(image), description


def _assert_no_overlap(fields: list[dict]) -> None:
    end = 0
    for field in fields:
        if field["offset"] < end:
            raise WriteError(
                f"{field['path']} at {field['offset']} overlaps the previous field ending at {end}"
            )
        end = field["offset"] + field["size"]


def decode(image: bytes, layout: dict, description: dict) -> list[str]:
    """Read the image back the way a reader would: by offset, not by trusting the writer."""
    problems: list[str] = []
    btheme = layout["structs"]["bTheme"]
    if len(image) != btheme["size"]:
        problems.append(f"image is {len(image)} bytes, sizeof(bTheme) is {btheme['size']}")
        return problems

    name_field = next(f for f in btheme["fields"] if f["name"] == NAME_FIELD)
    raw = image[name_field["offset"]:name_field["offset"] + name_field["size"]]
    decoded = raw.split(b"\0", 1)[0].decode("utf-8", "replace")
    if decoded != THEME_NAME:
        problems.append(f"name field reads {decoded!r}, expected {THEME_NAME!r}")

    tokens, _mapping, colours = load_inputs()
    del tokens
    for path, rgba in colours.items():
        field = field_for(layout, path)
        start = field["offset"]
        actual = tuple(image[start:start + 4])
        if actual != rgba:
            problems.append(f"{path} at {start} reads {actual}, tokens say {rgba}")
    return problems


def unmapped_bytes(image: bytes, description: dict) -> int:
    """How many bytes the theme leaves at zero (padding plus unmapped fields)."""
    covered = bytearray(len(image))
    for field in description["fields"]:
        covered[field["offset"]:field["offset"] + field["size"]] = b"\x01" * field["size"]
    return sum(1 for index, byte in enumerate(image) if not covered[index] and byte != 0)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="committed image == fresh build")
    parser.add_argument("--verify", action="store_true", help="decode the committed image")
    parser.add_argument("--report", action="store_true", help="print a summary table")
    args = parser.parse_args(argv)

    try:
        layout = load_layout()
        image, description = build_image(layout)
    except (WriteError, mapping_mod.MapError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1

    if args.verify:
        if not BIN_OUT.is_file():
            print(f"error: {BIN_OUT} does not exist", file=sys.stderr)
            return 1
        problems = decode(BIN_OUT.read_bytes(), layout, description)
        if problems:
            print("committed theme image does not match the tokens:")
            for problem in problems:
                print(f"  - {problem}")
            return 1
        print(
            f"OK: {display(BIN_OUT)} decodes to the token colours "
            f"({len(description['fields']) - 1} colours, {description['size']} bytes)"
        )
        return 0

    if args.check:
        if not BIN_OUT.is_file() or not JSON_OUT.is_file():
            print(f"error: {display(BIN_OUT)} or its manifest is missing", file=sys.stderr)
            return 1
        committed = json.loads(JSON_OUT.read_text(encoding="utf-8"))
        if committed != description:
            problems = []
            if committed.get("image_sha256") != description["image_sha256"]:
                problems.append("image hash differs")
            if committed.get("layout") != description["layout"]:
                problems.append("layout reference differs")
            if committed.get("mapping") != description["mapping"]:
                problems.append("token mapping differs")
            if len(committed.get("fields", [])) != len(description["fields"]):
                problems.append(
                    f"field count {len(committed.get('fields', []))} != {len(description['fields'])}"
                )
            # Not strict: the count mismatch is reported two lines up, and raising here would
            # replace a readable message with a traceback.
            for committed_field, fresh in zip(committed.get("fields", []),
                                              description["fields"], strict=False):
                if committed_field != fresh:
                    problems.append(f"{fresh['path']} moved or changed")
                    break
            if not problems:
                problems.append("manifest content differs")
            print("theme image is out of date:")
            for problem in problems:
                print(f"  - {problem}")
            return 1
        if BIN_OUT.read_bytes() != image:
            print("theme image is out of date: bytes differ")
            return 1
        print(
            f"OK: {display(BIN_OUT)} matches the generator "
            f"({description['size']} bytes, {len(description['fields']) - 1} colours)"
        )
        return 0

    if args.report:
        print(f"{description['theme_name']}  sizeof(bTheme) = {description['size']}")
        for field in description["fields"]:
            value = (
                field["value"]
                if field["kind"] == "string"
                else "#%02x%02x%02x%02x" % tuple(field["value"])
            )
            print(f"  +{field['offset']:>6}  {field['path']:<34} {value}")
        print(f"  zero bytes left: {unmapped_bytes(image, description)}")
        return 0

    DIST.mkdir(parents=True, exist_ok=True)
    BIN_OUT.write_bytes(image)
    JSON_OUT.write_text(json.dumps(description, indent=2) + "\n", encoding="utf-8")
    print(
        f"wrote {display(BIN_OUT)} ({len(image)} bytes) and "
        f"{display(JSON_OUT)} ({len(description['fields'])} fields)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
