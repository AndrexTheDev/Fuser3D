# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs the updater's signature check against a real tool and a real file.

The unit tests replace the process start with a seam, which proves what the code does with an answer.
They cannot prove that a real `signtool` gives that answer - that needs Windows, the Windows SDK and
a certificate. This script is the step that runs there, on the installer the CI just built and signed
with a throwaway certificate, and it checks the three outcomes that matter:

1. **Signed and intact** - the check passes and the package is staged.
2. **One byte appended after signing** - the manifest is rebuilt for the tampered bytes, so the
   digest agrees and only the signature can be the reason. This is the case an attacker produces.
3. **A file nobody signed** - refused with the same reason.

Every case is a property of the tool, not of this script's opinion: the exit codes and the error
reason come out of `updater.py`, which is why the manifest is rebuilt for each case instead of being
edited.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import subprocess
import sys
from pathlib import Path

import updater

UPDATER = Path(__file__).resolve().parent / "updater.py"

EXIT_OK = 0
EXIT_FAILED = 1


def _manifest(installer: Path, path: Path) -> Path:
    """A manifest that says exactly what this file is - so a refusal cannot be a digest mismatch."""
    data = installer.read_bytes()
    path.write_text(
        json.dumps(
            {
                "schema": 1,
                "channel": "stable",
                "version": "0.9.0",
                "url": installer.as_uri(),
                "sha256": hashlib.sha256(data).hexdigest(),
                "size": len(data),
            }
        ),
        encoding="utf-8",
    )
    return path


def _stage(installer: Path, workdir: Path, tag: str) -> subprocess.CompletedProcess[str]:
    manifest = _manifest(installer, workdir / f"{tag}.json")
    target = workdir / tag
    return subprocess.run(  # noqa: S603 - the argv is ours, the interpreter is this one
        [
            sys.executable,
            str(UPDATER),
            "stage",
            "--manifest",
            str(manifest),
            "--to",
            str(target),
            "--verify-signature",
        ],
        capture_output=True,
        text=True,
        check=False,
    )


def _verdict(label: str, accepted: bool, result: subprocess.CompletedProcess[str], staged: Path) -> bool:
    said = (result.stderr.strip().splitlines() or ["(stderr empty)"])[-1]
    if accepted:
        good = result.returncode == updater.EXIT_UPDATE and staged.is_file()
        expected = f"staged, exit {updater.EXIT_UPDATE}"
    else:
        good = (
            result.returncode == 1
            and "error[signature]" in result.stderr
            and not staged.exists()
        )
        expected = "refused with error[signature], nothing left behind"
    print(f"{'ok  ' if good else 'FAIL'} {label}")
    if not good:
        # Annotations are the only channel that survives a runner whose log nobody can fetch.
        print(f"::error title=sculper-signature::{label}: exit {result.returncode}, {said}")
    print(f"       expected: {expected}")
    print(f"       got:      exit {result.returncode}, {said}")
    return good


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--installer", required=True, type=Path,
                        help="the signed installer the check has to accept")
    parser.add_argument("--workdir", required=True, type=Path,
                        help="where the tampered copy, the manifest and the staged files go")
    args = parser.parse_args(argv)

    installer = args.installer.resolve()
    if not installer.is_file():
        print(f"error: {installer} does not exist - there is nothing to verify", file=sys.stderr)
        return 2
    # Resolved, not taken as given: the manifest carries a `file://` URL, and a relative path cannot
    # be one - the tampered copy lives under a directory the caller names, which may be relative.
    workdir = args.workdir.resolve()
    workdir.mkdir(parents=True, exist_ok=True)

    verdicts: list[bool] = []

    verdicts.append(
        _verdict(
            "the signed installer passes the Authenticode check",
            True,
            _stage(installer, workdir, "signed"),
            workdir / "signed" / installer.name,
        )
    )

    tampered = workdir / f"{installer.stem}-tampered{installer.suffix}"
    tampered.write_bytes(installer.read_bytes() + b"one byte after the signature")
    verdicts.append(
        _verdict(
            "a package with bytes appended after signing is refused",
            False,
            _stage(tampered, workdir, "tampered"),
            workdir / "tampered" / tampered.name,
        )
    )

    unsigned = workdir / "not-signed-at-all.exe"
    unsigned.write_bytes(os.urandom(8192))
    verdicts.append(
        _verdict(
            "a file nobody signed is refused",
            False,
            _stage(unsigned, workdir, "unsigned"),
            workdir / "unsigned" / unsigned.name,
        )
    )

    print(f"{sum(verdicts)}/{len(verdicts)} cases behaved as the updater promises")
    return EXIT_OK if all(verdicts) else EXIT_FAILED


if __name__ == "__main__":
    raise SystemExit(main())
