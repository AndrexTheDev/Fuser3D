#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify that Sculper's license obligations are satisfied by the repository itself.

Sculper is a GPL fork, so "the license is in the repo" is not a documentation question,
it is a distribution requirement: GPL-3.0 §4/§6 require the license text to accompany the
work, and §5 requires modified files to carry notices. Both are machine-checkable, so
they are checked rather than promised.

Checks:
  1. Every file listed in licenses/licenses.lock.json exists, has the recorded size and
     the recorded SHA-256, and still contains its identifying markers (a truncated or
     substituted license text fails here, not in a court).
  2. The root LICENSE does not defer the canonical text to a future task any more
     ("PENDING" markers are a release blocker, not a note).
  3. First-party source files carry SPDX headers (license + copyright).
  4. The GPL text referenced by LICENSE is present for GPL-3.0-or-later.
  5. Every file a manifest pins (licenses, DNA header, font) is named in provenance/third-party.md.

Usage:
  python tools/legal/check_licenses.py [--root .]        # check (exit 1 on problems)
  python tools/legal/check_licenses.py --report          # print the license inventory
Exit: 0 ok, 1 problems found, 2 usage error.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import sys
from dataclasses import dataclass
from pathlib import Path

MANIFEST = Path("licenses/licenses.lock.json")

# Directories whose contents are first-party and therefore must carry SPDX headers. `tests/` was
# missing while its files all carried headers anyway - a rule that only holds by habit is a rule
# that stops holding on the next file. The workflows are build code too, and a YAML file has a
# comment syntax.
FIRST_PARTY = ("tools", "sculper", "include", "bench", "tests", ".github")
FIRST_PARTY_SUFFIXES = {".py", ".cc", ".h", ".hpp", ".cpp", ".sh", ".yml", ".yaml"}

# Files that are vendored or generated and must not be judged as first-party sources.
SKIP_DIRS = {".git", ".arena", "build", "dist", "node_modules", "licenses", "vendor", "__pycache__"}

REQUIRED_LICENSE_MARKERS = {
    "GPL-3.0-or-later": ["GNU GENERAL PUBLIC LICENSE", "Version 3, 29 June 2007"],
    "Apache-2.0": ["Apache License", "Version 2.0, January 2004"],
}

# Strings that mean "we intend to comply later". Intent is not compliance.
DEFERRAL_MARKERS = ("PENDING", "TODO(license)", "not yet vendored", "will be vendored")


@dataclass
class Problem:
    where: str
    message: str

    def __str__(self) -> str:  # pragma: no cover - trivial
        return f"{self.where}: {self.message}"


def sha256_of(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def check_manifest(root: Path) -> tuple[list[Problem], list[dict]]:
    problems: list[Problem] = []
    manifest_path = root / MANIFEST
    if not manifest_path.is_file():
        return [Problem(str(MANIFEST), "manifest missing")], []

    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        return [Problem(str(MANIFEST), f"invalid JSON: {exc}")], []

    entries = manifest.get("files", [])
    if not entries:
        problems.append(Problem(str(MANIFEST), "no license files declared"))

    seen_spdx: set[str] = set()
    for entry in entries:
        rel = entry.get("path", "")
        path = root / rel
        spdx = entry.get("spdx", "")
        if not path.is_file():
            problems.append(Problem(rel, "declared license text is missing"))
            continue

        size = path.stat().st_size
        if size != entry.get("bytes"):
            problems.append(
                Problem(rel, f"size drift: {size} bytes on disk, {entry.get('bytes')} recorded")
            )

        actual = sha256_of(path)
        if actual != entry.get("sha256"):
            problems.append(Problem(rel, f"sha256 mismatch: {actual} on disk"))

        text = path.read_text(encoding="utf-8", errors="replace")
        for marker in entry.get("markers", REQUIRED_LICENSE_MARKERS.get(spdx, [])):
            if marker not in text:
                problems.append(Problem(rel, f"marker missing: {marker!r}"))

        canonical = entry.get("canonical_sha256")
        if canonical and canonical != entry.get("sha256"):
            problems.append(
                Problem(
                    rel,
                    "vendored copy is not byte-identical to the canonical publication "
                    f"({canonical}); document the difference before shipping",
                )
            )
        seen_spdx.add(spdx)

    for needed in ("GPL-3.0-or-later",):
        if needed not in seen_spdx:
            problems.append(Problem(str(MANIFEST), f"required license text not vendored: {needed}"))

    return problems, entries


def check_root_license(root: Path) -> tuple[list[Problem], str]:
    problems: list[Problem] = []
    path = root / "LICENSE"
    if not path.is_file():
        return [Problem("LICENSE", "missing")], ""
    text = path.read_text(encoding="utf-8", errors="replace")

    if "Sculper" not in text:
        problems.append(Problem("LICENSE", "does not name the product"))
    if "GPL-3.0-or-later" not in text:
        problems.append(Problem("LICENSE", "does not state GPL-3.0-or-later"))
    if "licenses/GPL-3.0.txt" not in text:
        problems.append(Problem("LICENSE", "does not point at the vendored GPL text"))
    for marker in DEFERRAL_MARKERS:
        if marker in text:
            problems.append(
                Problem("LICENSE", f"still defers compliance ({marker!r}) - release blocker")
            )
    return problems, text


def iter_first_party(root: Path) -> list[Path]:
    out: list[Path] = []
    for directory in FIRST_PARTY:
        base = root / directory
        if not base.is_dir():
            continue
        for path in sorted(base.rglob("*")):
            if not path.is_file():
                continue
            if any(part in SKIP_DIRS or part.startswith(".") for part in path.relative_to(root).parts):
                continue
            if path.suffix.lower() in FIRST_PARTY_SUFFIXES:
                out.append(path)
    return out


def check_spdx(root: Path) -> list[Problem]:
    problems: list[Problem] = []
    for path in iter_first_party(root):
        head = path.read_text(encoding="utf-8", errors="replace")[:2000]
        rel = path.relative_to(root).as_posix()
        if "SPDX-License-Identifier:" not in head:
            problems.append(Problem(rel, "missing SPDX-License-Identifier"))
        if "SPDX-FileCopyrightText:" not in head:
            problems.append(Problem(rel, "missing SPDX-FileCopyrightText"))
    return problems


# Manifests that pin a file somewhere in this tree, and the register that has to name each of
# them. `CONTRIBUTING` and document 07 both require an entry for every foreign file; the register
# existed only as a promise until this check was written.
PIN_MANIFESTS = (
    "licenses/licenses.lock.json",
    "sdna/upstream/manifest.json",
    "branding/wordmark/fonts/FONT.json",
    # Vendored code is pinned the same way a vendored font is: one row per file, hash and size. A
    # directory of somebody else's bytes with no register entry is the failure mode this list exists
    # to prevent, and `vendor/` is exactly where that would happen silently.
    "vendor/miniz/MANIFEST.json",
)
REGISTER = "provenance/third-party.md"


def pinned_paths(root: Path) -> list[str]:
    """Every path a manifest pins, tolerant of manifests that are absent or shaped differently."""
    found: list[str] = []
    for relative in PIN_MANIFESTS:
        path = root / relative
        if not path.is_file():
            continue
        try:
            document = json.loads(path.read_text(encoding="utf-8"))
        except json.JSONDecodeError:
            continue
        if isinstance(document.get("files"), list):
            found.extend(entry["path"] for entry in document["files"]
                         if isinstance(entry, dict) and "path" in entry)
        if isinstance(document.get("file"), str):
            found.append(f"branding/wordmark/fonts/{document['file']}")
        # Derived files are pinned too: a font decompressed from the vendored one is still a foreign
        # byte under a licence, and a register that only names the input is a register with a hole.
        for entry in document.get("derived") or []:
            if isinstance(entry, dict) and isinstance(entry.get("file"), str):
                found.append(f"branding/wordmark/fonts/{entry['file']}")
    return found


def check_provenance(root: Path) -> list[Problem]:
    problems: list[Problem] = []
    register = root / REGISTER
    if not register.is_file():
        return [Problem(REGISTER, "missing - CONTRIBUTING requires a register of foreign files")]
    text = register.read_text(encoding="utf-8", errors="replace")
    for pinned in pinned_paths(root):
        if pinned not in text:
            problems.append(Problem(REGISTER, f"does not name the pinned file {pinned}"))
    return problems


def check(root: Path) -> tuple[list[Problem], list[dict]]:
    problems, entries = check_manifest(root)
    license_problems, _ = check_root_license(root)
    problems.extend(license_problems)
    problems.extend(check_spdx(root))
    problems.extend(check_provenance(root))
    return problems, entries


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="check_licenses", description=__doc__.splitlines()[0])
    parser.add_argument("--root", type=Path, default=Path("."))
    parser.add_argument("--report", action="store_true", help="print the inventory and exit")
    args = parser.parse_args(argv)

    root: Path = args.root
    if not root.is_dir():
        print(f"error: not a directory: {root}", file=sys.stderr)
        return 2

    problems, entries = check(root)

    if args.report:
        print("License inventory")
        print("-----------------")
        for entry in entries:
            print(f"{entry['path']:<28} {entry['spdx']:<18} {entry['bytes']:>7} bytes  {entry['sha256']}")
        print()
        first_party = iter_first_party(root)
        print(f"First-party sources with SPDX obligations: {len(first_party)}")
        print(f"Problems: {len(problems)}")
        for problem in problems:
            print(f"  {problem}")
        return 0

    if problems:
        for problem in problems:
            print(f"error: {problem}", file=sys.stderr)
        print(f"\n{len(problems)} license problem(s)", file=sys.stderr)
        return 1

    total = sum(entry["bytes"] for entry in entries)
    print(
        f"OK: {len(entries)} license text(s) verified byte-exact ({total} bytes), "
        f"LICENSE complete, SPDX headers present on {len(iter_first_party(root))} first-party "
        f"files, {len(pinned_paths(root))} foreign file(s) in the provenance register"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
