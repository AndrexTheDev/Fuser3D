#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The upstream test files we run, pinned by content hash, and the cache they live in.

Dokument 08 M2 asks for "Blenders Python-Testsuite im CI". Blender's suite is a directory of
scripts that assume the *application*: most need a window, a GPU, a test-data tree or the
CMake harness that passes `--testdir`. Running all of it against a `bpy` module would be a
green light for nothing.

So the file that matters is the *manifest*: which upstream file, pinned to one git blob, with
what it is expected to do here, and - for everything that cannot run - why. A skip with a
reason is evidence; a suite that is silently not run is not.

Pinning uses the git blob hash (`sha1("blob <len>\\0" + content)`), which is what GitHub's
`git/contents` API returns. That means no second hash has to be invented and the check is the
same identity git itself uses.
"""

from __future__ import annotations

import hashlib
import json
import os
from dataclasses import dataclass
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
MANIFEST = Path(__file__).resolve().parent / "manifest.json"

#: What a file may be declared as. `needs-harness` is not "we could not be bothered": those
#: scripts parse `--testdir`/`--src-testdir`/`--oiiotool` and are driven by Blender's own
#: CMake test runner against a full source tree.
EXPECTATIONS = ("passes", "reports", "fails", "needs-harness")
KINDS = ("test", "helper")


class ManifestError(Exception):
    """The manifest cannot be used. Never raised for a measured difference."""


@dataclass
class Entry:
    path: str
    kind: str
    blob: str
    bytes: int
    expect: str = ""
    reason: str = ""
    covers: str = ""
    observed: str = ""

    @property
    def is_test(self) -> bool:
        return self.kind == "test"


@dataclass
class Manifest:
    upstream: dict
    entries: list[Entry]

    @property
    def tests(self) -> list[Entry]:
        return [entry for entry in self.entries if entry.is_test]

    @property
    def helpers(self) -> list[Entry]:
        return [entry for entry in self.entries if not entry.is_test]

    def by_path(self, path: str) -> Entry:
        for entry in self.entries:
            if entry.path == path:
                return entry
        raise KeyError(path)


def load(path: str | os.PathLike = MANIFEST) -> Manifest:
    data = json.loads(Path(path).read_text(encoding="utf-8"))
    if data.get("schema") != 1:
        raise ManifestError(f"schema {data.get('schema')!r}, expected 1")
    entries = [Entry(**{key: value for key, value in item.items()
                        if key in Entry.__dataclass_fields__})
               for item in data["entries"]]
    return Manifest(upstream=data["upstream"], entries=entries)


def git_blob_sha(data: bytes) -> str:
    """The identity git uses for a file's content."""
    header = f"blob {len(data)}\0".encode()
    return hashlib.sha1(header + data).hexdigest()


def validate(manifest: Manifest, minimum_tests: int = 12) -> list[str]:
    problems: list[str] = []
    tests = manifest.tests
    if len(tests) < minimum_tests:
        problems.append(f"{len(tests)} runnable tests, the manifest promises at least "
                        f"{minimum_tests}")

    seen: set[str] = set()
    for entry in manifest.entries:
        where = entry.path
        if where in seen:
            problems.append(f"{where}: listed twice")
        seen.add(where)
        if entry.kind not in KINDS:
            problems.append(f"{where}: kind {entry.kind!r} is not one of {', '.join(KINDS)}")
        if len(entry.blob) != 40 or any(c not in "0123456789abcdef" for c in entry.blob):
            problems.append(f"{where}: blob {entry.blob!r} is not a git object hash")
        if entry.bytes <= 0:
            problems.append(f"{where}: size {entry.bytes}")
        if entry.kind == "test":
            if entry.expect not in EXPECTATIONS:
                problems.append(f"{where}: expect {entry.expect!r} is not one of "
                                f"{', '.join(EXPECTATIONS)}")
            if entry.expect in ("reports", "fails", "needs-harness") and \
                    len(entry.reason.strip()) < 20:
                problems.append(f"{where}: '{entry.expect}' needs a reason somebody can check")
            if entry.expect == "reports" and not entry.observed:
                problems.append(f"{where}: 'reports' needs the marker it reports")
            if len(entry.covers.strip()) < 8:
                problems.append(f"{where}: says nothing about what it covers")

    covered = {entry.expect for entry in tests}
    if len(covered) < 2:
        problems.append("every test has the same expectation - the manifest is not looking")
    return problems


def cache_root() -> Path:
    """Downloaded upstream files: input, not artifact, so they stay out of Git."""
    return Path(os.environ.get("SCULPER_BLENDER_TEST_CACHE",
                               REPO_ROOT / ".cache" / "blender-tests"))


def local_path(manifest: Manifest, entry: Entry) -> Path:
    return cache_root() / manifest.upstream["commit"] / entry.path


def missing(manifest: Manifest) -> list[Entry]:
    return [entry for entry in manifest.entries if not local_path(manifest, entry).exists()]
