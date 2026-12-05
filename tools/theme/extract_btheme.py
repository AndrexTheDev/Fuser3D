#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Extract the bTheme field inventory from the vendored upstream header.

Output: sdna/btheme-5.2.json - every struct, every field, its type, array size and kind
(color / float / int / string / struct / padding), plus provenance (tag, commit, blob id,
sha256 of the source file).

What this proves and what it does not: it proves which fields exist and what they hold,
because it is parsed from the same header the renderer compiles. It does NOT prove how the
theme XML names them - that is the loader's business and needs a reference build (M1).

Usage:
  python tools/theme/extract_btheme.py            # write the JSON
  python tools/theme/extract_btheme.py --check     # fail if the JSON is stale
  python tools/theme/extract_btheme.py --report    # inventory summary
Exit: 0 ok, 1 stale/invalid, 2 usage error.
"""

from __future__ import annotations

import argparse
import json
import sys
from collections import Counter
from pathlib import Path

import btheme_spec as spec_mod


def build(root: Path) -> dict:
    source = root / spec_mod.DEFAULT_SOURCE.relative_to(spec_mod.ROOT)
    if not source.is_file():
        raise SystemExit(f"error: vendored header missing: {source}")
    parsed = spec_mod.parse(source.read_text(encoding="utf-8"))
    return spec_mod.to_json(parsed, spec_mod.upstream_metadata(source, root))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="extract_btheme", description=__doc__.splitlines()[0])
    parser.add_argument("--root", type=Path, default=spec_mod.ROOT)
    parser.add_argument("--check", action="store_true", help="fail if the committed JSON is stale")
    parser.add_argument("--report", action="store_true", help="print an inventory summary")
    args = parser.parse_args(argv)

    root: Path = args.root
    output = root / spec_mod.DEFAULT_OUTPUT.relative_to(spec_mod.ROOT)

    try:
        payload = build(root)
    except spec_mod.ParseError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    rendered = json.dumps(payload, indent=2) + "\n"

    if args.report:
        parsed = spec_mod.from_json(payload)
        leaves = parsed.leaves()
        colors = parsed.color_paths()
        kinds = Counter(entry.kind for entry in leaves.values())
        meta = payload["upstream"]
        print("bTheme inventory")
        print("----------------")
        print(f"source      : {meta.get('path')} @ {meta.get('tag')} ({meta.get('commit', '?')[:12]})")
        print(f"structs     : {len(parsed.structs)}")
        print(f"leaves      : {len(leaves)}")
        print(f"colours     : {len(colors)}")
        print(f"by kind     : {dict(sorted(kinds.items()))}")
        print()
        per_struct = Counter(path.split(".")[0] for path in colors)
        for name, count in per_struct.most_common():
            print(f"  {name:<28} {count:>4} colour field(s)")
        return 0

    if args.check:
        if not output.is_file():
            print(f"missing: {output}", file=sys.stderr)
            return 1
        if output.read_text(encoding="utf-8") != rendered:
            print(f"stale: {output} (run extract_btheme.py)", file=sys.stderr)
            return 1
        print(f"btheme spec up to date ({output.name})")
        return 0

    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(rendered, encoding="utf-8")
    parsed = spec_mod.from_json(payload)
    print(
        f"wrote {output} ({len(parsed.structs)} structs, "
        f"{len(parsed.leaves())} leaves, {len(parsed.color_paths())} colours)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
