#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""What a release needs before it may be signed - and what is still missing.

Document 12 describes the signing chain, and `sign.py` prints the exact commands. What it does not
answer is the question the release job asks first: *are the files there?* Signing a build that does
not exist produces a confusing `signtool: file not found` somewhere in the middle of a runbook;
signing a build that exists but has no certificate produces a package users cannot install without
a warning.

This module answers both, in that order, with exit codes that let CI tell the two apart:

    0  everything present, the plan can run
    1  artifacts are missing (nothing to sign yet)
    2  artifacts are there, but no certificate is configured

It never signs anything. Signing needs the certificate, and the certificate needs a legal entity
that does not exist yet (document 12, §7).
"""

from __future__ import annotations

import argparse
import os
from collections.abc import Mapping
import sys
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

# What the release job signs, in the order the runbook signs it: binaries first, package second.
ARTIFACTS = (
    "build/bin/sculper.exe",
    "build/bin/sculper-launcher.exe",
    "build/Sculper.msix",
)

CERTIFICATE_ENV = "SCULPER_PFX_BASE64"

MISSING_ARTIFACTS = 1
NO_CERTIFICATE = 2


@dataclass(frozen=True)
class Artifact:
    path: str
    exists: bool
    size: int

    @property
    def line(self) -> str:
        if not self.exists:
            return f"missing   {self.path}"
        return f"present   {self.path}  {self.size} bytes"


def artifacts(root: Path = ROOT, paths: tuple[str, ...] = ARTIFACTS) -> list[Artifact]:
    found: list[Artifact] = []
    for path in paths:
        candidate = root / path
        if candidate.is_file():
            found.append(Artifact(path, True, candidate.stat().st_size))
        else:
            found.append(Artifact(path, False, 0))
    return found


def certificate(environment: Mapping[str, str] | None = None) -> bool:
    """True when the CI secret that carries the .pfx is set and not obviously empty."""
    # `os.environ` is a `_Environ`, not a `dict`; `Mapping` is the interface we actually use.
    variables: Mapping[str, str] = os.environ if environment is None else environment
    return bool(variables.get(CERTIFICATE_ENV, "").strip())


def plan(root: Path = ROOT, environment: dict[str, str] | None = None) -> list[str]:
    """The release job as an ordered checklist, including the reason for each step."""
    steps = [
        "1. build (cmake + ctest) - a signature is a statement about reproducible code",
        "2. python3 tools/packaging/msix.py --check - manifest matches identity.json",
        "3. python3 tools/packaging/sign.py --check - publisher parses, PFN stable",
        f"4. write the certificate from ${CERTIFICATE_ENV} to a temporary .pfx",
        "5. python3 tools/packaging/sign.py --cert <pfx> - subject matches the publisher",
        "6. sign binaries, then the package (signtool /fd SHA256 + timestamp)",
        "7. signtool verify /pa /v - an unverified signature is not a signature",
    ]
    state = artifacts(root)
    if any(not artifact.exists for artifact in state):
        steps.append("blocked: at least one artifact is missing (see --check)")
    elif not certificate(environment):
        steps.append(f"blocked: {CERTIFICATE_ENV} is not set - unsigned, no release")
    else:
        steps.append("ready: all artifacts and the certificate are present")
    return steps


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="report artifacts and certificate")
    parser.add_argument("--plan", action="store_true", help="print the ordered release checklist")
    parser.add_argument("--root", type=Path, default=ROOT)
    arguments = parser.parse_args(argv)
    root = arguments.root.resolve()

    if arguments.plan:
        for line in plan(root):
            print(line)
        return 0

    state = artifacts(root)
    for artifact in state:
        print(artifact.line)
    has_certificate = certificate()
    print(f"certificate  {CERTIFICATE_ENV}: {'set' if has_certificate else 'not set'}")

    missing = [artifact.path for artifact in state if not artifact.exists]
    if missing:
        print(f"\n{len(missing)} artifact(s) missing - nothing to sign yet")
        return MISSING_ARTIFACTS
    if not has_certificate:
        print("\nartifacts complete, but no certificate - unsigned builds do not ship")
        return NO_CERTIFICATE
    print("\nready to sign")
    return 0


if __name__ == "__main__":
    sys.exit(main())
