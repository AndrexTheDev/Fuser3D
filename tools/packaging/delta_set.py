# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds the `deltas` list of a manifest from a directory of builds.

A format nobody can produce is a format nobody uses, so this is the other half of the chain support
in `updater.py`:

* `--chain` (the default) writes one hop per **consecutive** release - `0.8.0 -> 0.8.1`,
  `0.8.1 -> 0.9.0` - which is the honest shape of a release history: between two neighbouring builds
  little changes, and a client two versions behind walks two short hops instead of downloading
  everything.
* `--direct` writes a hop from **every** known build straight to the target. Cheap to build and it
  turns a three-version gap into one patch, at the price of a bigger patch.

Both can be combined, and both write only what the manifest can verify: each hop declares its result
digest and size (`to_sha256`, `to_size`), and the hop that lands on the target declares the target's
own digest, which is the same number the manifest carries anyway.

What this script does *not* decide is what goes into a release: it never publishes, never signs and
never guesses a version - `--target` has to name a build that exists.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

from typing import TypedDict

import delta
from updater import UpdateError, Version


# Functional form because one of the keys is a Python keyword: the manifest says `from`, and a data
# class that renamed it would be a second spelling of the same thing.
DeltaDocument = TypedDict(
    "DeltaDocument",
    {"from": str, "to": str, "url": str, "sha256": str, "size": int, "to_sha256": str, "to_size": int},
)

EXIT_OK = 0
EXIT_USAGE = 2


def _digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


#: How a release names its files: `Sculper-0.9.0-setup.exe`, `0.9.1-beta.1.exe`. The version has to
#: be found *in* the name, because the real artifacts carry a product name around it.
VERSION_IN_NAME = re.compile(r"(\d+\.\d+\.\d+(?:-[0-9A-Za-z.]+)?)")


def version_of(path: Path) -> Version | None:
    """The version a file name claims, or None when it claims none."""
    for candidate in (path.stem, *(match.group(1) for match in VERSION_IN_NAME.finditer(path.stem))):
        try:
            return Version.parse(candidate)
        except (ValueError, IndexError, UpdateError):
            continue
    return None


def discover(directory: Path) -> dict[Version, Path]:
    """Every `*.exe` in `directory` that names a version, keyed by that version."""
    builds: dict[Version, Path] = {}
    for path in sorted(directory.glob("*.exe")):
        version = version_of(path)
        if version is None:
            continue
        if version in builds:
            raise SystemExit(f"error: two builds claim to be {version}: {builds[version]} and {path}")
        builds[version] = path
    return builds


def plan(builds: dict[Version, Path], target: Version, *, mode: str) -> list[tuple[Version, Version]]:
    """The hops to build, as (from, to) pairs, in release order."""
    ordered = sorted(builds)
    if target not in builds:
        raise SystemExit(f"error: no build for the target {target} in {sorted(map(str, builds))}")
    if mode == "direct":
        return [(version, target) for version in ordered if version < target]
    hops: list[tuple[Version, Version]] = []
    for older, newer in zip(ordered, ordered[1:], strict=False):
        if newer <= target:
            hops.append((older, newer))
    # Building only the consecutive hops leaves a client one step behind without a patch, which is a
    # gap nobody would choose; so the last consecutive hop is followed by the one straight to the
    # target, unless the target is the last build.
    last = hops[-1][1] if hops else None
    if last is not None and last != target:
        hops.append((last, target))
    return hops


def build(builds: dict[Version, Path], hops: list[tuple[Version, Version]], out_dir: Path,
          *, url_prefix: str = "") -> list[DeltaDocument]:
    """Writes each patch and returns the `deltas` entries that point at it."""
    out_dir.mkdir(parents=True, exist_ok=True)
    entries: list[DeltaDocument] = []
    for source_version, target_version in hops:
        source = builds[source_version].read_bytes()
        target = builds[target_version].read_bytes()
        patch = delta.create_delta(source, target)
        name = f"{source_version}-to-{target_version}.scdl"
        written = out_dir / name
        written.write_bytes(patch)
        entries.append(
            {
                "from": str(source_version),
                "to": str(target_version),
                # Without a prefix the patch is advertised where it was written: a manifest full of
                # bare file names is a manifest the updater refuses, and rightly so.
                "url": f"{url_prefix}{name}" if url_prefix else written.resolve().as_uri(),
                "sha256": _digest(patch),
                "size": len(patch),
                "to_sha256": _digest(target),
                "to_size": len(target),
            }
        )
    return entries


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--builds", required=True, type=Path,
                        help="directory of versioned installers, named `<version>.exe`")
    parser.add_argument("--target", required=True,
                        help="the version the manifest describes")
    parser.add_argument("--out", required=True, type=Path, help="where the patches go")
    parser.add_argument("--mode", choices=("chain", "direct", "both"), default="chain",
                        help="consecutive hops, direct hops from every build, or both")
    parser.add_argument("--url-prefix", default="",
                        help="prepended to every patch name, e.g. `https://download.sculper.dev/0.9.0/`")
    parser.add_argument("--write-manifest", type=Path, default=None,
                        help="patch an existing manifest JSON in place with these entries")
    args = parser.parse_args(argv)

    builds = discover(args.builds)
    if not builds:
        print(f"error: no versioned builds in {args.builds}", file=sys.stderr)
        return EXIT_USAGE
    target = Version.parse(args.target)
    modes = ("chain", "direct") if args.mode == "both" else (args.mode,)
    hops: list[tuple[Version, Version]] = []
    for mode in modes:
        for hop in plan(builds, target, mode=mode):
            if hop not in hops:
                hops.append(hop)
    entries = build(builds, sorted(hops, key=lambda hop: (hop[0].key(), hop[1].key())), args.out,
                    url_prefix=args.url_prefix)

    if args.write_manifest is not None:
        document = json.loads(args.write_manifest.read_text(encoding="utf-8"))
        document["deltas"] = entries
        args.write_manifest.write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")
        print(f"wrote {len(entries)} delta(s) into {args.write_manifest}")
    else:
        print(json.dumps({"deltas": entries}, indent=2))
    total = sum(entry["size"] for entry in entries)
    print(f"{len(entries)} patch(es), {total} bytes in total, for {sorted(map(str, builds))}",
          file=sys.stderr)
    return EXIT_OK


if __name__ == "__main__":
    raise SystemExit(main())
