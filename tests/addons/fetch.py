#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Download the pinned add-on tarballs into the cache and verify every sha256.

    python3 tests/addons/fetch.py             # everything not cached yet
    python3 tests/addons/fetch.py --verify    # re-hash everything cached, download nothing

The cache lives in `.cache/addons` and is not in Git: this is input data, and 300 MB of
tarballs in a repository is a cost that buys nothing. What *is* in Git is the pin - the
commit and the hash - which is what makes the download reproducible.

`--verify` is the mode a nightly job wants: it proves that the bytes on this machine are
the bytes the corpus names, without touching the network.
"""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import corpus as corpus_mod  # noqa: E402


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--corpus", type=Path,
                        default=Path(__file__).resolve().parent / "corpus.json")
    parser.add_argument("--verify", action="store_true",
                        help="only check what is already cached; never download")
    parser.add_argument("--only", action="append", default=[], metavar="SLUG")
    args = parser.parse_args(argv)

    loaded = corpus_mod.load(args.corpus)
    problems = corpus_mod.validate(loaded)
    if problems:
        for problem in problems:
            print(f"corpus: {problem}", file=sys.stderr)
        return 1

    failures = 0
    for addon in loaded.third_party:
        if args.only and addon.slug not in args.only:
            continue
        path = corpus_mod.tarball_path(addon)
        cached = path.exists()
        if not cached and args.verify:
            print(f"missing  {addon.slug:<24} {addon.repo}@{addon.commit[:8]}")
            failures += 1
            continue
        try:
            corpus_mod.ensure_tarball(addon, allow_download=not args.verify)
        except Exception as exception:
            print(f"FAILED   {addon.slug:<24} {exception}")
            failures += 1
            continue
        state = "verified" if cached else "fetched "
        print(f"{state} {addon.slug:<24} {path.stat().st_size // 1024:>6} KB  "
              f"{addon.repo}@{addon.commit[:8]}")

    print(f"\n{len(loaded.third_party)} pinned tarballs, {failures} problem(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
