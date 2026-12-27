# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for tools/legal/check_licenses.py.

Every test builds a throwaway repository in a temporary directory: the point is to prove
that the gate *fails* on the mistakes that actually happen (a truncated text, a rewritten
hash, a file that quietly loses its SPDX header), not that the happy path is happy.
"""

from __future__ import annotations

import hashlib
import json
import tempfile
import unittest
from pathlib import Path
from typing import Any

import check_licenses as cl

LICENSE_TEXT = """                    GNU GENERAL PUBLIC LICENSE
                       Version 3, 29 June 2007

 Copyright (C) 2007 Free Software Foundation, Inc. <https://fsf.org/>
END OF TERMS AND CONDITIONS
How to Apply These Terms to Your New Programs
"""

GOOD_LICENSE = """Sculper

This program is free software: you can redistribute it and/or modify it under the terms of
the GNU General Public License, version 3 or later.

The full license text is vendored as licenses/GPL-3.0.txt.

SPDX-License-Identifier: GPL-3.0-or-later
"""

SOURCE_WITH_SPDX = """# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
print("hello")
"""


def write(path: Path, text: str) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")
    return path


class RepoFixture:
    def __init__(self, root: Path) -> None:
        self.root = root
        write(root / "LICENSE", GOOD_LICENSE)
        text = write(root / "licenses" / "GPL-3.0.txt", LICENSE_TEXT)
        digest = hashlib.sha256(text.read_bytes()).hexdigest()
        write(root / "tools" / "demo.py", SOURCE_WITH_SPDX)
        # JSON-shaped on purpose: the fields are rewritten with different value types below
        # (sizes, digests), so the fixture types them as `Any` rather than as the schema.
        self.manifest: dict[str, Any] = {
            "schema": 1,
            "files": [
                {
                    "path": "licenses/GPL-3.0.txt",
                    "spdx": "GPL-3.0-or-later",
                    "bytes": text.stat().st_size,
                    "sha256": digest,
                    "canonical_sha256": digest,
                    "markers": ["GNU GENERAL PUBLIC LICENSE", "Version 3, 29 June 2007"],
                }
            ],
        }
        write(root / "licenses" / "licenses.lock.json", json.dumps(self.manifest, indent=2))
        # The register has to name every pinned file; the fixture names the one it pins.
        write(root / "provenance" / "third-party.md",
              "# Fremde Bytes\n\n| Datei | Lizenz |\n| --- | --- |\n"
              "| `licenses/GPL-3.0.txt` | GPL-3.0-or-later |\n")

    def problems(self) -> list[str]:
        found, _ = cl.check(self.root)
        return [str(p) for p in found]


class GplTextTest(unittest.TestCase):
    def test_clean_repository_passes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fixture = RepoFixture(Path(tmp))
            self.assertEqual(fixture.problems(), [])

    def test_missing_vendored_text_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fixture = RepoFixture(Path(tmp))
            (Path(tmp) / "licenses" / "GPL-3.0.txt").unlink()
            problems = fixture.problems()
            self.assertTrue(any("missing" in p for p in problems), problems)

    def test_truncated_text_fails_on_size_and_hash(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fixture = RepoFixture(Path(tmp))
            path = Path(tmp) / "licenses" / "GPL-3.0.txt"
            path.write_text(LICENSE_TEXT[:60], encoding="utf-8")
            problems = fixture.problems()
            self.assertTrue(any("size drift" in p for p in problems), problems)
            self.assertTrue(any("sha256 mismatch" in p for p in problems), problems)

    def test_missing_marker_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fixture = RepoFixture(Path(tmp))
            # Rewrite text and manifest consistently: hash matches, but the content is not
            # the GPL. Only the marker check can catch this.
            path = Path(tmp) / "licenses" / "GPL-3.0.txt"
            write(path, "This is not a license.\n")
            fixture.manifest["files"][0]["bytes"] = path.stat().st_size
            fixture.manifest["files"][0]["sha256"] = hashlib.sha256(path.read_bytes()).hexdigest()
            fixture.manifest["files"][0]["canonical_sha256"] = fixture.manifest["files"][0]["sha256"]
            write(Path(tmp) / "licenses" / "licenses.lock.json", json.dumps(fixture.manifest))
            problems = fixture.problems()
            self.assertTrue(any("marker missing" in p for p in problems), problems)

    def test_canonical_hash_mismatch_is_flagged(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fixture = RepoFixture(Path(tmp))
            fixture.manifest["files"][0]["canonical_sha256"] = "0" * 64
            write(Path(tmp) / "licenses" / "licenses.lock.json", json.dumps(fixture.manifest))
            problems = fixture.problems()
            self.assertTrue(any("canonical publication" in p for p in problems), problems)

    def test_missing_manifest_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            RepoFixture(Path(tmp))
            (Path(tmp) / "licenses" / "licenses.lock.json").unlink()
            found, _ = cl.check(Path(tmp))
            self.assertTrue(any("manifest missing" in str(p) for p in found))

    def test_gpl_must_be_vendored(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fixture = RepoFixture(Path(tmp))
            fixture.manifest["files"][0]["spdx"] = "MIT"
            write(Path(tmp) / "licenses" / "licenses.lock.json", json.dumps(fixture.manifest))
            problems = fixture.problems()
            self.assertTrue(any("required license text not vendored" in p for p in problems))


class RootLicenseTest(unittest.TestCase):
    def test_missing_license_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            RepoFixture(Path(tmp))
            (Path(tmp) / "LICENSE").unlink()
            found, _ = cl.check(Path(tmp))
            self.assertTrue(any(str(p).startswith("LICENSE: missing") for p in found))

    def test_pending_marker_blocks(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fixture = RepoFixture(Path(tmp))
            write(
                Path(tmp) / "LICENSE",
                GOOD_LICENSE + "\nPENDING: full GPL text will be vendored later.\n",
            )
            problems = fixture.problems()
            self.assertTrue(any("defers compliance" in p for p in problems), problems)

    def test_license_must_point_at_vendored_text(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fixture = RepoFixture(Path(tmp))
            write(Path(tmp) / "LICENSE", GOOD_LICENSE.replace("licenses/GPL-3.0.txt", "somewhere"))
            problems = fixture.problems()
            self.assertTrue(any("vendored GPL text" in p for p in problems), problems)


class SpdxTest(unittest.TestCase):
    def test_missing_spdx_header_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fixture = RepoFixture(Path(tmp))
            write(Path(tmp) / "sculper" / "core" / "thing.cc", "int main() { return 0; }\n")
            problems = fixture.problems()
            self.assertTrue(any("SPDX-License-Identifier" in p for p in problems), problems)
            self.assertTrue(any("SPDX-FileCopyrightText" in p for p in problems), problems)

    def test_vendored_directories_are_not_judged(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fixture = RepoFixture(Path(tmp))
            write(Path(tmp) / "licenses" / "upstream.py", "print('third party')\n")
            self.assertEqual(fixture.problems(), [])

    def test_header_must_be_in_the_head_of_the_file(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fixture = RepoFixture(Path(tmp))
            padding = "# filler\n" * 400
            write(Path(tmp) / "tools" / "far_header.py", padding + SOURCE_WITH_SPDX)
            problems = fixture.problems()
            self.assertTrue(any("far_header.py" in p for p in problems), problems)


class ProvenanceTest(unittest.TestCase):
    """The register is a promise until something reads it. These tests read it."""

    def test_a_missing_register_is_a_problem(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fixture = RepoFixture(Path(tmp))
            (Path(tmp) / "provenance" / "third-party.md").unlink()
            problems = fixture.problems()
            self.assertTrue(any("third-party.md" in p for p in problems), problems)

    def test_a_pinned_file_missing_from_the_register_is_a_problem(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fixture = RepoFixture(Path(tmp))
            write(Path(tmp) / "provenance" / "third-party.md", "# Fremde Bytes\n")
            problems = fixture.problems()
            self.assertTrue(
                any("licenses/GPL-3.0.txt" in p for p in problems), problems
            )

    def test_the_upstream_manifest_is_read_too(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fixture = RepoFixture(Path(tmp))
            write(Path(tmp) / "sdna" / "upstream" / "manifest.json", json.dumps(
                {"files": [{"path": "sdna/upstream/DNA_theme_types.h"}]}))
            problems = fixture.problems()
            self.assertTrue(any("DNA_theme_types.h" in p for p in problems), problems)

    def test_the_font_manifest_is_read_too(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fixture = RepoFixture(Path(tmp))
            write(Path(tmp) / "branding" / "wordmark" / "fonts" / "FONT.json",
                  json.dumps({"file": "inter.woff2"}))
            problems = fixture.problems()
            self.assertTrue(any("inter.woff2" in p for p in problems), problems)

    def test_a_derived_font_must_be_registered_too(self) -> None:
        # A decompressed font is still a foreign byte under a licence. Pinning only the input would
        # let a second copy of somebody else's font into the tree without a provenance row.
        with tempfile.TemporaryDirectory() as tmp:
            fixture = RepoFixture(Path(tmp))
            fonts = Path(tmp) / "branding" / "wordmark" / "fonts"
            fonts.mkdir(parents=True, exist_ok=True)
            (fonts / "inter.woff2").write_bytes(b"woff2")
            (fonts / "inter.ttf").write_bytes(b"ttf")
            write(fonts / "FONT.json",
                  json.dumps({"file": "inter.woff2",
                              "derived": [{"file": "inter.ttf", "from": "inter.woff2"}]}))
            register = Path(tmp) / "provenance" / "third-party.md"
            register.write_text(register.read_text(encoding="utf-8")
                                + "| `branding/wordmark/fonts/inter.woff2` | OFL-1.1 |\n",
                                encoding="utf-8")
            problems = fixture.problems()
            self.assertTrue(any("inter.ttf" in p for p in problems), problems)
            # And once both are named, the gate is quiet about them.
            register.write_text(register.read_text(encoding="utf-8")
                                + "| `branding/wordmark/fonts/inter.ttf` | OFL-1.1 |\n",
                                encoding="utf-8")
            self.assertEqual(fixture.problems(), [])

    def test_the_real_repository_names_every_pinned_file(self) -> None:
        # The gate against the checkout itself: if a new vendored file is pinned and not
        # registered, this is the test that says so on the next CI run.
        root = Path(__file__).resolve().parents[2]
        self.assertEqual(cl.check_provenance(root), [])


class CliTest(unittest.TestCase):
    def test_cli_exit_codes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            RepoFixture(Path(tmp))
            self.assertEqual(cl.main(["--root", tmp]), 0)
            (Path(tmp) / "licenses" / "GPL-3.0.txt").unlink()
            self.assertEqual(cl.main(["--root", tmp]), 1)
            self.assertEqual(cl.main(["--root", str(Path(tmp) / "does-not-exist")]), 2)

    def test_report_mode_does_not_fail(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            RepoFixture(Path(tmp))
            (Path(tmp) / "licenses" / "GPL-3.0.txt").unlink()
            self.assertEqual(cl.main(["--root", tmp, "--report"]), 0)


if __name__ == "__main__":
    unittest.main()
