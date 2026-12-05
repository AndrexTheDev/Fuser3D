# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for the signing chain, using real certificates generated on the fly.

The interesting claim is not that a string comparison works - it is that the certificate subject,
the Publisher in the manifest and the Package Family Name stay the same thing. So most tests here
create an actual self-signed certificate with the identity's subject and push it through OpenSSL,
which is the same path an operator takes with a real .pfx.
"""

from __future__ import annotations

import contextlib
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "packaging"))

import sign as sg  # noqa: E402

IDENTITY = json.loads(sg.IDENTITY.read_text(encoding="utf-8"))
PUBLISHER = IDENTITY["identity"]["publisher"]
PFN = "Sculper.Sculper3D_3b0vg3mmeebj2"
HAS_OPENSSL = shutil.which("openssl") is not None


def make_certificate(directory: Path, subject: str, password: str | None = None) -> tuple[Path, Path]:
    """Create a self-signed certificate and (optionally) a .pfx for it."""
    key = directory / "key.pem"
    cert = directory / "cert.pem"
    # OpenSSL writes the DN in the order given and prints it in RFC 2253 (reversed) form; a CA
    # does the same with the conventional C-first encoding, which is why the canonical string
    # (CN first) has to be reversed before it is handed to -subj.
    parts = [part.replace("= ", "=") for part in subject.split(", ")]
    subj = "/" + "/".join(reversed(parts))
    subprocess.run(
        ["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
         "-keyout", str(key), "-out", str(cert), "-subj", subj],
        check=True, capture_output=True, timeout=180,
    )
    if password is None:
        return cert, key
    pfx = directory / "cert.pfx"
    subprocess.run(
        ["openssl", "pkcs12", "-export", "-out", str(pfx), "-inkey", str(key),
         "-in", str(cert), "-passout", f"pass:{password}"],
        check=True, capture_output=True, timeout=180,
    )
    return pfx, key


class SubjectTest(unittest.TestCase):
    def test_parse_and_format_is_canonical(self) -> None:
        for written in (
            "C=DE, O=Sculper, CN=Sculper Contributors",
            "CN=Sculper Contributors,O=Sculper,C=DE",
            "cn=Sculper Contributors, o=Sculper, c=DE",
        ):
            with self.subTest(written=written):
                self.assertEqual(sg.normalise(written), PUBLISHER)

    def test_escaped_comma_in_a_value(self) -> None:
        attributes = sg.parse_subject("CN=Sculper\\, Inc., O=Sculper, C=DE")
        self.assertEqual(attributes[0].value, "Sculper, Inc.")
        self.assertEqual(sg.format_subject(attributes), "CN=Sculper, Inc., O=Sculper, C=DE")

    def test_state_is_written_as_s(self) -> None:
        self.assertEqual(sg.format_subject(sg.parse_subject("C=DE, ST=Bavaria")), "ST=Bavaria, C=DE")

    def test_malformed_subjects_are_refused(self) -> None:
        for text in ("", "   ", "CN", "CN=Sculper, schnickschnack", "O=, C=DE"):
            with self.subTest(text=text):
                with self.assertRaises(sg.SignError):
                    sg.parse_subject(text)

    def test_identity_publisher_is_canonical(self) -> None:
        self.assertEqual(sg.normalise(PUBLISHER), PUBLISHER)


class CertificateTest(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)

    @unittest.skipUnless(HAS_OPENSSL, "openssl not installed")
    def test_pem_subject_matches_the_publisher(self) -> None:
        cert, _ = make_certificate(self.dir, PUBLISHER)
        subject = sg.read_certificate_subject(cert)
        problems, _notes = sg.compare_with_certificate(PUBLISHER, subject)
        self.assertEqual(problems, [])

    @unittest.skipUnless(HAS_OPENSSL, "openssl not installed")
    def test_password_protected_pfx(self) -> None:
        pfx, _ = make_certificate(self.dir, PUBLISHER, password="geheim")
        self.assertEqual(
            sg.normalise(sg.read_certificate_subject(pfx, "geheim")), sg.normalise(PUBLISHER)
        )

    @unittest.skipUnless(HAS_OPENSSL, "openssl not installed")
    def test_wrong_password_is_an_error(self) -> None:
        pfx, _ = make_certificate(self.dir, PUBLISHER, password="geheim")
        with self.assertRaises(sg.SignError):
            sg.read_certificate_subject(pfx, "falsch")

    @unittest.skipUnless(HAS_OPENSSL, "openssl not installed")
    def test_a_different_subject_is_reported_with_both_strings(self) -> None:
        cert, _ = make_certificate(self.dir, "CN=Sculper GmbH, O=Sculper GmbH, C=DE")
        subject = sg.read_certificate_subject(cert)
        problems, _ = sg.compare_with_certificate(PUBLISHER, subject)
        self.assertTrue(problems)
        joined = "\n".join(problems)
        self.assertIn(PUBLISHER, joined)
        self.assertIn("Sculper GmbH", joined)
        self.assertIn("0x800B0109", joined)

    @unittest.skipUnless(HAS_OPENSSL, "openssl not installed")
    def test_pfn_is_derived_from_the_certificate_subject(self) -> None:
        # The point of the whole exercise: the certificate's subject fixes the product identity.
        cert, _ = make_certificate(self.dir, PUBLISHER)
        subject = sg.read_certificate_subject(cert)
        self.assertEqual(sg.family_name("Sculper.Sculper3D", sg.normalise(subject)), PFN)

    @unittest.skipUnless(HAS_OPENSSL, "openssl not installed")
    def test_other_subject_yields_other_pfn(self) -> None:
        other = sg.family_name("Sculper.Sculper3D", "CN=Sculper GmbH, O=Sculper GmbH, C=DE")
        self.assertNotEqual(other, PFN)

    def test_missing_certificate_is_named(self) -> None:
        with self.assertRaises(sg.SignError):
            sg.read_certificate_subject(self.dir / "nope.pfx", "x")

    def test_reversed_spelling_keeps_the_pfn(self) -> None:
        # DER order C,O,CN and CN,O,C name the same entity; the PFN is computed over the
        # canonical spelling, so an operator who pastes the CA's paperwork in another order does
        # not accidentally fork the product identity.
        reversed_subject = "C=DE,O=Sculper,CN=Sculper Contributors"
        self.assertEqual(
            sg.family_name_of(sg.normalise(reversed_subject)), sg.family_name_of(PUBLISHER)
        )

    def test_spelling_difference_is_a_note_not_a_failure(self) -> None:
        problems, notes = sg.compare_with_certificate(PUBLISHER, "CN=Sculper Contributors,O=Sculper,C=DE")
        self.assertEqual(problems, [])
        self.assertTrue(notes)


class PlanTest(unittest.TestCase):
    def test_signtool_command_shape(self) -> None:
        commands = sg.signing_plan(
            files=["build/Sculper.msix"], certificate="cert.pfx",
            timestamp=sg.TIMESTAMP_URL, password_env="PFX_PASSWORD",
        )
        sign, verify = commands
        self.assertEqual(sign[:2], ["signtool", "sign"])
        for flag in ("/fd", "/td", "/tr", "/f", "/p"):
            self.assertIn(flag, sign)
        self.assertIn("SHA256", sign)
        self.assertIn(sg.TIMESTAMP_URL, sign)
        self.assertIn("%PFX_PASSWORD%", sign)
        self.assertEqual(verify, ["signtool", "verify", "/pa", "/v", "build/Sculper.msix"])

    def test_osslsigncode_is_offered_for_linux(self) -> None:
        commands = sg.signing_plan(
            files=["app.exe"], certificate="cert.pfx",
            timestamp=sg.TIMESTAMP_URL, password_env="PFX_PASSWORD", tool="osslsigncode",
        )
        sign, verify = commands
        self.assertEqual(sign[0], "osslsigncode")
        self.assertIn("sha256", sign)
        self.assertEqual(verify[0], "osslsigncode")

    def test_unknown_tool(self) -> None:
        with self.assertRaises(sg.SignError):
            sg.signing_plan(
                files=["a"], certificate="c", timestamp="t", password_env="P", tool="magic"
            )

    def test_powershell_translates_the_password_variable(self) -> None:
        commands = sg.signing_plan(
            files=["a.msix"], certificate="c.pfx", timestamp="t", password_env="PFX_PASSWORD"
        )
        text = sg.render(commands, "powershell")
        self.assertIn("$env:PFX_PASSWORD", text)
        self.assertNotIn("%PFX_PASSWORD%", text, "cmd syntax in a .ps1 yields an empty password")

    def test_bash_render_quotes_spaces(self) -> None:
        text = sg.render([["signtool", "sign", "/f", "my cert.pfx"]], "bash")
        self.assertIn("'my cert.pfx'", text)

    def test_json_render_is_parseable(self) -> None:
        commands = sg.signing_plan(
            files=["a"], certificate="c", timestamp="t", password_env="P"
        )
        self.assertEqual(json.loads(sg.render(commands, "json")), commands)


class CommandLineTest(unittest.TestCase):
    def run_main(self, args: list[str]) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = sg.main(args)
        return code, out.getvalue(), err.getvalue()

    def test_check_on_the_repository(self) -> None:
        code, output, _ = self.run_main(["--check"])
        self.assertEqual(code, 0, output)
        self.assertIn(PUBLISHER, output)
        self.assertIn(PFN, output)

    def test_print_pfn_matches_the_packaging_tool(self) -> None:
        code, output, _ = self.run_main(["--print-pfn"])
        self.assertEqual(code, 0)
        self.assertEqual(output.strip(), PFN)

    def test_what_if_warns_about_a_new_identity(self) -> None:
        code, output, _ = self.run_main(["--what-if", "CN=Sculper GmbH, O=Sculper GmbH, C=DE"])
        self.assertEqual(code, 0)
        self.assertIn("different product", output)
        self.assertNotIn(PFN, output)

    def test_what_if_same_subject_keeps_the_pfn(self) -> None:
        code, output, _ = self.run_main(["--what-if", "C=DE, O=Sculper, CN=Sculper Contributors"])
        self.assertEqual(code, 0)
        self.assertIn(PFN, output)
        self.assertIn("stays stable", output)

    @unittest.skipUnless(HAS_OPENSSL, "openssl not installed")
    def test_matching_certificate_passes_with_a_password(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            pfx, _ = make_certificate(Path(tmp), PUBLISHER, password="geheim")
            os.environ["SCULPER_TEST_PFX"] = "geheim"
            self.addCleanup(os.environ.pop, "SCULPER_TEST_PFX", None)
            code, output, err = self.run_main(
                ["--cert", str(pfx), "--password-env", "SCULPER_TEST_PFX"]
            )
            self.assertEqual(code, 0, output + err)
            self.assertIn("names the same publisher", output)
            self.assertIn(PFN, output)

    @unittest.skipUnless(HAS_OPENSSL, "openssl not installed")
    def test_mismatched_certificate_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            cert, _ = make_certificate(Path(tmp), "CN=Somebody Else, O=Other, C=DE")
            code, output, _ = self.run_main(["--cert", str(cert), "--no-password"])
            self.assertEqual(code, 1)
            self.assertIn("0x800B0109", output)

    def test_missing_password_environment_is_explained(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            code, _, err = self.run_main(
                ["--cert", str(Path(tmp) / "x.pfx"), "--password-env", "SURELY_NOT_SET"]
            )
            self.assertEqual(code, 2)
            self.assertIn("SURELY_NOT_SET", err)

    def test_emit_uses_the_real_executable_name(self) -> None:
        code, output, _ = self.run_main(["--emit", "bash"])
        self.assertEqual(code, 0)
        self.assertIn("build/bin/sculper.exe", output)
        self.assertIn("build/Sculper.msix", output)


if __name__ == "__main__":
    unittest.main()
