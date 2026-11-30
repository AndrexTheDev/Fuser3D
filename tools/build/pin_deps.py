#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Download, hash and pin the third-party archives listed in deps.lock.json.

This is the tool that *creates* the pins, so the hashes in the repository are never
hand-typed (hand-typed hashes are how supply-chain bugs look before they explode).

    pin_deps.py --verify            downloads what is missing, verifies every hash
    pin_deps.py --update            recomputes size + sha256 for local archives, rewrites the lock
    pin_deps.py --list              show the resolved download plan

Design notes:
* downloads go to ``--dir`` (default build/deps), never into the repository;
* an existing archive is re-verified, not re-downloaded;
* ``--update`` only rewrites entries whose archive it actually saw, and marks the hash source
  as "computed from download" so the provenance stays visible;
* the tool never silently upgrades a version: it hashes what the lock points at.

Exit: 0 ok, 1 verification failed, 2 usage/config error.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import sys
import tempfile
import urllib.error
import urllib.request
from pathlib import Path

DEFAULT_DEPS = Path("tools/build/deps.lock.json")
DEFAULT_DIR = Path("build/deps")
CHUNK = 1 << 20


class PinError(Exception):
    """Configuration or IO problem."""


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(CHUNK), b""):
            digest.update(chunk)
    return digest.hexdigest()


def download(url: str, target: Path, *, timeout: int = 120) -> int:
    """Stream url to target atomically. Returns byte count."""
    target.parent.mkdir(parents=True, exist_ok=True)
    tmp = target.with_suffix(target.suffix + ".part")
    written = 0
    try:
        with urllib.request.urlopen(url, timeout=timeout) as response, tmp.open("wb") as out:
            while chunk := response.read(CHUNK):
                out.write(chunk)
                written += len(chunk)
        shutil.move(str(tmp), str(target))
    except (urllib.error.URLError, OSError) as exc:
        tmp.unlink(missing_ok=True)
        raise PinError(f"download failed: {url}: {exc}") from exc
    return written


def load(path: Path) -> dict:
    try:
        return json.loads(path.read_text())
    except (OSError, json.JSONDecodeError) as exc:
        raise PinError(f"cannot read {path}: {exc}") from exc


def print_plan(packages: list[dict]) -> None:
    print(f"{'package':<16}{'archive':<30}{'state'}")
    print("-" * 78)
    for pkg in packages:
        state = "pinned" if pkg.get("sha256") else "UNPINNED"
        print(f"{pkg['name']:<16}{pkg['archive']:<30}{state}")


def verify(packages: list[dict], directory: Path, *, fetch: bool) -> int:
    problems = 0
    for pkg in packages:
        archive = directory / pkg["archive"]
        if not archive.exists():
            if not fetch:
                print(f"{pkg['name']:<16}missing (fetch disabled): {archive}")
                problems += 1
                continue
            print(f"{pkg['name']:<16}downloading {pkg['url']}")
            try:
                size = download(pkg["url"], archive)
            except PinError as exc:
                print(f"{pkg['name']:<16}ERROR {exc}")
                problems += 1
                continue
            print(f"{pkg['name']:<16}downloaded {size} bytes")

        expected = pkg.get("sha256")
        if not expected:
            print(f"{pkg['name']:<16}UNPINNED - run --update to record a hash")
            problems += 1
            continue

        actual = sha256_file(archive)
        if actual != expected:
            print(f"{pkg['name']:<16}MISMATCH\n  expected {expected}\n  actual   {actual}")
            problems += 1
            continue

        if pkg.get("bytes") and archive.stat().st_size != pkg["bytes"]:
            print(f"{pkg['name']:<16}size drift: expected {pkg['bytes']}, got {archive.stat().st_size}")
            problems += 1
            continue

        print(f"{pkg['name']:<16}ok ({pkg.get('pin_quality', 'unknown')})")

    return 1 if problems else 0


def update(packages: list[dict], directory: Path, lock: dict, lock_path: Path) -> int:
    changed = 0
    for pkg in packages:
        archive = directory / pkg["archive"]
        if not archive.exists():
            print(f"{pkg['name']:<16}skipped (archive not present)")
            continue
        digest = sha256_file(archive)
        size = archive.stat().st_size
        if pkg.get("sha256") == digest and pkg.get("bytes") == size:
            continue
        pkg["sha256"] = digest
        pkg["bytes"] = size
        pkg.setdefault("pin_quality", "git-archive")
        pkg["sha256_source"] = "computed from download"
        changed += 1
        print(f"{pkg['name']:<16}updated {digest[:16]}… ({size} bytes)")

    if changed:
        lock_path.write_text(json.dumps(lock, indent=2, ensure_ascii=False) + "\n")
        print(f"\n{changed} pin(s) written to {lock_path}")
    else:
        print("\nno changes")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="pin_deps", description="Download and verify pinned third-party archives.")
    parser.add_argument("--deps", type=Path, default=DEFAULT_DEPS)
    parser.add_argument("--dir", type=Path, default=DEFAULT_DIR)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--verify", action="store_true", help="verify (downloads missing archives)")
    group.add_argument("--update", action="store_true", help="record size+sha256 of local archives")
    group.add_argument("--list", action="store_true", help="show the plan only")
    parser.add_argument("--no-fetch", action="store_true", help="with --verify: never download")
    args = parser.parse_args(argv)

    try:
        lock = load(args.deps)
        packages = lock.get("packages", [])
        if not packages:
            raise PinError("lock file contains no packages")

        if args.list:
            print_plan(packages)
            return 0
        if args.verify:
            return verify(packages, args.dir, fetch=not args.no_fetch)
        return update(packages, args.dir, lock, args.deps)
    except PinError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
