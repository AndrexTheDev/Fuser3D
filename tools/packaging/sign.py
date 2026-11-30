#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Everything about signing that does not need a certificate.

Two facts drive this file:

1. **The certificate's subject must equal the Publisher in the manifest, character for
   character.** A mismatch is `signtool` error 0x800B0109, or an MSIX Windows refuses to install.
2. **The Package Family Name is derived from that subject.** A new subject is a new product for
   Windows: no updates over the existing installation, user settings stranded in the old
   container. `docs/12-signierung.md` calls this the last station where the name can change for
   free, which makes it worth checking *before* the certificate is bought.

So: `--check` validates the Publisher as it stands today (parses, canonical form, PFN), `--cert`
compares a real certificate against it and explains the discrepancy, `--what-if` shows what a
candidate subject would cost, and `--emit` prints the exact command lines for the release job.
Nothing here signs anything: that needs the certificate, and pretending otherwise would be the
one thing this repository is not allowed to do.

Usage
    sign.py --check
    sign.py --what-if "CN=Sculper GmbH, O=Sculper GmbH, C=DE"
    sign.py --cert release.pfx --password-env PFX_PASSWORD
    sign.py --emit powershell --file build/bin/sculper.exe --file build/Sculper.msix

Exit: 0 consistent, 1 inconsistency found, 2 usage/environment error.
"""

from __future__ import annotations

import argparse
import json
import os
import shlex
import shutil
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
IDENTITY_NAME = "Sculper.Sculper3D"
IDENTITY = ROOT / "packaging" / "msix" / "identity.json"
TIMESTAMP_URL = "http://timestamp.digicert.com"
PASSWORD_ENV = "PFX_PASSWORD"

sys.path.insert(0, str(ROOT / "tools" / "packaging"))
import msix  # noqa: E402

# Windows compares the Publisher with the certificate subject; the canonical order is most
# specific first (RFC 2253 / what `certutil -dump` prints).
CANONICAL_ORDER = ("CN", "OU", "O", "L", "S", "ST", "C")


class SignError(RuntimeError):
    pass


@dataclass(frozen=True)
class Attribute:
    key: str
    value: str


def parse_subject(text: str) -> list[Attribute]:
    """Parse an RFC 2253 style distinguished name, honouring backslash escapes."""
    attributes: list[Attribute] = []
    current: list[str] = []
    escaped = False
    for char in text.strip():
        if escaped:
            current.append(char)
            escaped = False
            continue
        if char == "\\":
            escaped = True
            continue
        if char == ",":
            attributes.append(_attribute("".join(current)))
            current = []
            continue
        current.append(char)
    tail = "".join(current).strip()
    if tail:
        attributes.append(_attribute(tail))
    if not attributes:
        raise SignError(f"empty subject: {text!r}")
    return attributes


def _attribute(chunk: str) -> Attribute:
    chunk = chunk.strip()
    if "=" not in chunk:
        raise SignError(f"subject attribute without '=': {chunk!r}")
    key, value = chunk.split("=", 1)
    key = key.strip().upper()
    value = value.strip()
    if key == "S":
        key = "ST"  # OpenSSL prints the state as S, Windows compares it as S - keep one form.
    if not value:
        raise SignError(f"subject attribute {key} is empty")
    return Attribute(key, value)


def format_subject(attributes: list[Attribute]) -> str:
    """Canonical spelling: known keys in Windows order, unknown keys after them, unchanged."""
    def rank(attribute: Attribute) -> int:
        return CANONICAL_ORDER.index(attribute.key) if attribute.key in CANONICAL_ORDER else 99

    ordered = sorted(enumerate(attributes), key=lambda pair: (rank(pair[1]), pair[0]))
    return ", ".join(f"{attribute.key}={attribute.value}" for _, attribute in ordered)


def normalise(subject: str) -> str:
    return format_subject(parse_subject(subject))


def read_certificate_subject(path: Path, password: str | None = None) -> str:
    """Ask OpenSSL what the certificate actually says.

    OpenSSL instead of a Python crypto library on purpose: it is what an operator has on the
    machine that holds the key, it reads both .pfx and .pem, and it prints the subject in the form
    Windows compares.
    """
    openssl = shutil.which("openssl")
    if not openssl:
        raise SignError("openssl not found - install it, or inspect the certificate manually")
    if not path.is_file():
        raise SignError(f"{path} does not exist")
    if path.suffix.lower() in {".pfx", ".p12"}:
        argv = [
            openssl, "pkcs12", "-in", str(path), "-clcerts", "-nokeys", "-legacy",
            "-passin", f"pass:{password or ''}",
        ]
        completed = subprocess.run(argv, capture_output=True, text=True, timeout=120, check=False)
        if completed.returncode != 0:
            # -legacy is required for older PFX files (RC2); retry without it for modern ones.
            argv.remove("-legacy")
            completed = subprocess.run(argv, capture_output=True, text=True, timeout=120, check=False)
        if completed.returncode != 0:
            raise SignError(f"cannot read {path}: {completed.stderr.strip()[:300]}")
        pem = Path(str(path) + ".pem")
        temp_created = not pem.exists()
        if temp_created:
            pem.write_text(completed.stdout, encoding="utf-8")
        try:
            return _subject_of(openssl, pem)
        finally:
            if temp_created:
                pem.unlink(missing_ok=True)
    return _subject_of(openssl, path)


def _subject_of(openssl: str, path: Path) -> str:
    completed = subprocess.run(
        [openssl, "x509", "-in", str(path), "-noout", "-subject", "-nameopt", "RFC2253"],
        capture_output=True, text=True, timeout=60,
        check=False,
    )
    if completed.returncode != 0:
        raise SignError(f"cannot read {path}: {completed.stderr.strip()[:300]}")
    text = completed.stdout.strip()
    prefix = "subject="
    if not text.startswith(prefix):
        raise SignError(f"unexpected openssl output: {text[:200]!r}")
    return text[len(prefix):].strip()


def compare_with_certificate(publisher: str, cert_subject: str) -> tuple[list[str], list[str]]:
    """Compare the stored Publisher with the certificate subject.

    The comparison is on the canonical form: OpenSSL prints RFC 2253 without spaces after the
    commas while a CA's paperwork usually has them, and both name the same entity. Ordering and
    spacing are therefore normalised before comparing - but a spelling difference is still
    reported, so nobody is surprised when the manifest and the certificate look different.
    """
    problems: list[str] = []
    notes: list[str] = []
    canonical_publisher = normalise(publisher)
    canonical_cert = normalise(cert_subject)
    if canonical_publisher != canonical_cert:
        problems.append(
            "the Publisher in packaging/msix/identity.json is not the certificate subject:\n"
            f"    identity.json : {publisher}\n"
            f"    certificate   : {cert_subject}"
        )
    elif family_name_of(publisher) != family_name_of(canonical_cert):
        # Defensive: two spellings of the same name are the same product, and the PFN proves it.
        problems.append(
            "the same subject spells two different Package Family Names:\n"
            f"    identity.json : {family_name_of(publisher)}\n"
            f"    certificate   : {family_name_of(canonical_cert)}"
        )
    elif publisher != cert_subject:
        notes.append(
            "same name, different spelling - signtool compares the canonical form:\n"
            f"    identity.json : {publisher}\n"
            f"    certificate   : {cert_subject}"
        )
    if normalise(publisher) != publisher:
        problems.append(
            f"the Publisher is not in canonical form; Windows compares it as written.\n"
            f"    stored      : {publisher}\n"
            f"    canonical   : {normalise(publisher)}"
        )
    if problems:
        problems.append(
            "signtool refuses this pairing (0x800B0109), and Windows would install the package "
            "under a different Package Family Name.\n"
            "Decide once: either the certificate is reissued with the stored subject, or the "
            "Publisher is changed here - and then the PFN changes with it."
        )
    return problems, notes


def family_name(name: str, publisher: str) -> str:
    return msix.package_family_name(name, publisher)


def family_name_of(publisher: str) -> str:
    """PFN for the stored identity name - the only name the manifest can have."""
    return msix.package_family_name(IDENTITY_NAME, publisher)


def signing_plan(
    *,
    files: list[str],
    certificate: str,
    timestamp: str,
    password_env: str,
    tool: str = "signtool",
) -> list[list[str]]:
    """The argv of every command, so the release job has nothing to interpret."""
    commands: list[list[str]] = []
    if tool == "signtool":
        for path in files:
            commands.append([
                "signtool", "sign", "/fd", "SHA256", "/tr", timestamp, "/td", "SHA256",
                "/f", certificate, "/p", f"%{password_env}%", path,
            ])
        commands.append(["signtool", "verify", "/pa", "/v", *files])
    elif tool == "osslsigncode":
        for path in files:
            commands.append([
                "osslsigncode", "sign", "-pkcs12", certificate,
                "-pass", f"env:{password_env}", "-t", timestamp, "-h", "sha256",
                "-in", path, "-out", path + ".signed",
            ])
            commands.append(["osslsigncode", "verify", "-in", path + ".signed"])
    else:
        raise SignError(f"unknown signing tool {tool!r}")
    return commands


def render(commands: list[list[str]], style: str) -> str:
    if style == "json":
        return json.dumps(commands, indent=2)
    if style == "powershell":
        # PowerShell spells the password variable differently from cmd; emitting %PFX_PASSWORD%
        # into a .ps1 file produces a silently empty password argument, so translate it here.
        lines = []
        for command in commands:
            parts = []
            for part in command:
                if part.startswith("%") and part.endswith("%") and len(part) > 2:
                    parts.append(f"$env:{part[1:-1]}")
                elif " " in part:
                    parts.append(f'"{part}"')
                else:
                    parts.append(part)
            lines.append(" ".join(parts))
        return "\n".join(lines)
    if style == "bash":
        return "\n".join(" ".join(shlex.quote(part) for part in command) for command in commands)
    raise SignError(f"unknown style {style!r}")


def default_files(identity: dict) -> list[str]:
    name = identity["identity"]["name"]
    return [f"build/bin/{identity['application']['executable']}", f"build/{name.split('.')[0]}.msix"]


def check_identity(identity: dict) -> list[str]:
    problems: list[str] = []
    publisher = identity["identity"]["publisher"]
    try:
        normalise(publisher)
    except SignError as error:
        return [f"Publisher is not a distinguished name: {error}"]
    if normalise(publisher) != publisher:
        problems.append(
            f"Publisher is not canonical: stored {publisher!r}, canonical {normalise(publisher)!r}"
        )
    pfn = family_name(identity["identity"]["name"], publisher)
    if not pfn.startswith(identity["identity"]["name"] + "_"):
        problems.append(f"derived PFN {pfn!r} does not start with the identity name")
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="sign", description="Check the signing chain without a certificate."
    )
    parser.add_argument("--identity", type=Path, default=IDENTITY)
    parser.add_argument("--check", action="store_true", help="validate the stored Publisher")
    parser.add_argument("--cert", type=Path, help=".pfx/.p12/.pem certificate to compare")
    parser.add_argument("--password-env", default=PASSWORD_ENV, help="env var holding the password")
    parser.add_argument("--no-password", action="store_true", help="certificate has no password")
    parser.add_argument("--what-if", metavar="SUBJECT", help="show the PFN a subject would produce")
    parser.add_argument("--emit", choices=("powershell", "bash", "json"), help="print commands")
    parser.add_argument("--tool", choices=("signtool", "osslsigncode"), default="signtool")
    parser.add_argument("--timestamp", default=TIMESTAMP_URL)
    parser.add_argument("--file", action="append", default=[], help="file to sign (repeatable)")
    parser.add_argument("--print-pfn", action="store_true")
    args = parser.parse_args(argv)

    try:
        identity = json.loads(args.identity.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        print(f"error: cannot read {args.identity}: {error}", file=sys.stderr)
        return 2

    ident = identity["identity"]
    pfn = family_name(ident["name"], ident["publisher"])
    status = 0

    if args.print_pfn:
        print(pfn)

    if args.check or not any((args.cert, args.what_if, args.emit, args.print_pfn)):
        problems = check_identity(identity)
        if problems:
            for problem in problems:
                print(f"  - {problem}")
            status = 1
        else:
            print(
                f"Publisher ok: {ident['publisher']}\n"
                f"  canonical: {normalise(ident['publisher'])}\n"
                f"  PFN      : {pfn}"
            )

    if args.what_if:
        candidate = normalise(args.what_if)
        candidate_pfn = family_name(ident["name"], candidate)
        print(f"\nwhat-if subject : {candidate}")
        print(f"  PFN           : {candidate_pfn}")
        if candidate != normalise(ident["publisher"]):
            print(
                "  -> different from the stored Publisher: Windows would treat this as a "
                "different product.\n"
                "     Installed copies would not update, and their settings would stay behind "
                "in the old container."
            )
        else:
            print("  -> identical to the stored Publisher; PFN stays stable.")

    if args.cert:
        password = None if args.no_password else os.environ.get(args.password_env)
        if password is None and not args.no_password:
            print(
                f"error: set {args.password_env} (or pass --no-password for an unprotected "
                f"certificate); the value must never appear on the command line in a log",
                file=sys.stderr,
            )
            return 2
        try:
            subject = read_certificate_subject(args.cert, password)
        except SignError as error:
            print(f"error: {error}", file=sys.stderr)
            return 2
        problems, notes = compare_with_certificate(ident["publisher"], subject)
        for note in notes:
            print(f"note: {note}")
        if problems:
            print("\n".join(problems))
            status = 1
        else:
            print(
                f"\ncertificate subject names the same publisher: {subject}\n"
                f"  PFN {family_name_of(normalise(subject))}"
            )

    if args.emit:
        files = args.file or default_files(identity)
        commands = signing_plan(
            files=files,
            certificate=str(args.cert or "cert.pfx"),
            timestamp=args.timestamp,
            password_env=args.password_env,
            tool=args.tool,
        )
        print(render(commands, args.emit))
        print(
            "\nOnly on tags, never on every push: a signature is a statement about the code "
            "inside the file.",
            file=sys.stderr,
        )

    return status


if __name__ == "__main__":
    raise SystemExit(main())
