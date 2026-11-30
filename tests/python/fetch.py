#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Download the pinned upstream test files and verify every blob hash.

    python3 tests/python/fetch.py             # everything not cached yet
    python3 tests/python/fetch.py --verify    # re-hash the cache, download nothing

The files come from the GitHub contents API at the pinned commit, which returns the base64
blob GitHub stores. The check is `git blob sha1` of the bytes, the same identity git uses -
so a file that arrives mangled (line endings, a proxy that rewrites text) is rejected here
rather than turning into a confusing test failure later.
"""

from __future__ import annotations

import argparse
import base64
import json
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import upstream  # noqa: E402


def download(manifest: upstream.Manifest, entry: upstream.Entry) -> bytes:
    url = (f"repos/{manifest.upstream['repo']}/contents/tests/python/{entry.path}"
           f"?ref={manifest.upstream['commit']}")
    completed = subprocess.run(["gh", "api", url, "--jq", ".content"],
                               capture_output=True, text=True)
    if completed.returncode != 0:
        raise RuntimeError(f"gh api failed for {entry.path}: {completed.stderr.strip()[:200]}")
    return base64.b64decode(completed.stdout)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--manifest", type=Path, default=upstream.MANIFEST)
    parser.add_argument("--verify", action="store_true",
                        help="only re-hash what is cached; never download")
    parser.add_argument("--only", action="append", default=[], metavar="PATH")
    args = parser.parse_args(argv)

    manifest = upstream.load(args.manifest)
    problems = upstream.validate(manifest)
    if problems:
        for problem in problems:
            print(f"manifest: {problem}", file=sys.stderr)
        return 1

    failures = 0
    for entry in manifest.entries:
        if args.only and entry.path not in args.only:
            continue
        target = upstream.local_path(manifest, entry)
        cached = target.exists()
        if not cached:
            if args.verify:
                print(f"missing  {entry.path:<34} {entry.blob[:10]}")
                failures += 1
                continue
            try:
                data = download(manifest, entry)
            except Exception as exception:
                print(f"FAILED   {entry.path:<34} {exception}")
                failures += 1
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
        else:
            data = target.read_bytes()

        digest = upstream.git_blob_sha(data)
        if digest != entry.blob:
            print(f"MISMATCH {entry.path:<34} blob {digest[:12]}… != {entry.blob[:12]}…")
            failures += 1
            continue
        if len(data) != entry.bytes:
            print(f"MISMATCH {entry.path:<34} {len(data)} bytes != {entry.bytes}")
            failures += 1
            continue
        print(f"{'verified' if cached else 'fetched '} {entry.path:<34} {len(data):>7} B")

    print(f"\n{len(manifest.entries)} pinned files, {failures} problem(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
