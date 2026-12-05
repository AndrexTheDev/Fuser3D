# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The installer checker, tested the way it is meant to fail.

A checker that only ever runs against the real script proves that the real script is right today. What
matters is that it catches the mistake - so every test here takes the script, breaks exactly one
property, and insists on the named problem. The same shape as the mutation tests in `test_legal.py`:
if a rule cannot be made to fail, it is not a rule.
"""

from __future__ import annotations

import copy
import json
import tempfile
import unittest
from pathlib import Path

import installer
import sign

REAL = installer.SCRIPT.read_text(encoding="utf-8")


def identity() -> dict:
    return json.loads(installer.IDENTITY.read_text(encoding="utf-8"))


def msix_identity() -> dict:
    return json.loads(installer.MSIX_IDENTITY.read_text(encoding="utf-8"))


def problems_for(text: str, ident: dict | None = None) -> list[installer.Problem]:
    return installer.check(installer.parse(text), ident or identity(), msix_identity())


def names(problems: list[installer.Problem]) -> set[str]:
    return {problem.check for problem in problems}


class ParseTest(unittest.TestCase):
    def test_sections_and_entries(self) -> None:
        script = installer.parse(REAL)
        for section in ("setup", "languages", "tasks", "files", "icons", "registry", "run", "code"):
            self.assertIn(section, script.sections, section)
        self.assertTrue(script.entries("registry"))
        self.assertIn("InitializeSetup", script.code)

    def test_semicolon_is_a_separator_not_a_comment(self) -> None:
        # The bug this test exists for: treating Inno's inline `;` as a comment leaves every entry
        # with one field, and three checks then pass on an empty section.
        entry = installer.parse('; a comment\n[Registry]\nRoot: HKA; Subkey: "A"; Flags: x\n')
        fields = entry.entries("Registry")[0].fields
        self.assertEqual(fields["root"], "HKA")
        self.assertEqual(fields["subkey"], '"A"')
        self.assertEqual(fields["flags"], "x")

    def test_a_semicolon_inside_a_value_survives(self) -> None:
        parsed = installer.parse('[Files]\nSource: "a;b.exe"; DestDir: "{app}"\n')
        self.assertEqual(parsed.entries("Files")[0].get("source"), '"a;b.exe"')

    def test_defines_are_resolved(self) -> None:
        script = installer.parse(REAL)
        # Inno escapes a literal brace by doubling the opening one, which is why the AppId reads
        # `{{GUID}` in the script and means `{GUID}`.
        self.assertEqual(script.resolve("{#AppId}").strip("{}"), identity()["app_id"])
        self.assertEqual(script.resolve("{#SignToolName}"), "sculper")

    def test_an_unknown_define_is_left_alone(self) -> None:
        script = installer.parse(REAL)
        # Silently turning it into an empty string would let a typo pass as a match.
        self.assertEqual(script.resolve("{#NoSuchName}"), "{#NoSuchName}")

    def test_comments_and_includes(self) -> None:
        script = installer.parse(REAL)
        self.assertTrue(any("generated" in path.replace("\\", "/") for path in script.includes))


class FileListTest(unittest.TestCase):
    def test_collect_files_skips_build_droppings(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "plugins").mkdir()
            (root / "sculper.exe").write_bytes(b"MZ")
            (root / "sculper.pdb").write_bytes(b"symbols")
            (root / "sculper.lib").write_bytes(b"imports")
            (root / "plugins" / "mesh.dll").write_bytes(b"MZ")
            found = installer.collect_files(root)
        self.assertEqual(found, ["plugins/mesh.dll", "sculper.exe"])

    def test_collect_files_refuses_an_empty_build(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(installer.InstallerError):
                installer.collect_files(Path(tmp) / "nothing-here")

    def test_destinations(self) -> None:
        self.assertEqual(installer.destination_for("sculper.exe"), "{app}")
        self.assertEqual(installer.destination_for("plugins/mesh.dll"), "{app}\\plugins")
        self.assertEqual(installer.destination_for("data/icons/x.png"), "{app}\\data")
        # Not everything in a subdirectory belongs in a subdirectory: a stray .txt stays at the top.
        self.assertEqual(installer.destination_for("notes/readme.txt"), "{app}")

    def test_files_section_is_one_line_per_file(self) -> None:
        text = installer.files_section(["sculper.exe", "plugins/mesh.dll"])
        lines = [line for line in text.splitlines() if line.startswith("Source:")]
        self.assertEqual(len(lines), 2)
        self.assertIn('{#FileRoot}\\plugins\\mesh.dll', lines[1])
        self.assertIn('DestDir: "{app}\\plugins"', lines[1])
        self.assertIn("Flags: ignoreversion", lines[0])

    def test_generated_file_round_trips(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "bin"
            root.mkdir()
            (root / "sculper.exe").write_bytes(b"MZ")
            out = Path(tmp) / "generated" / "files.iss"
            self.assertEqual(installer.run_files(root, out), 0)
            self.assertIn("sculper.exe", out.read_text(encoding="utf-8"))


class TheRealScriptTest(unittest.TestCase):
    def test_every_property_holds(self) -> None:
        problems = problems_for(REAL)
        self.assertEqual(problems, [], [p.message for p in problems])

    def test_the_command_line_agrees(self) -> None:
        self.assertEqual(installer.main(["--check"]), 0)

    def test_no_arguments_is_a_usage_error(self) -> None:
        self.assertEqual(installer.main([]), 2)


class MutationTest(unittest.TestCase):
    """Each test breaks one property and insists on the named problem."""

    def assert_problem(self, text: str, name: str, ident: dict | None = None) -> None:
        found = names(problems_for(text, ident))
        self.assertIn(name, found, f"{name} not reported; got {sorted(found)}")

    def test_a_changed_app_id_is_caught(self) -> None:
        broken = REAL.replace(
            "{{6B1D2A4E-7C3F-4E58-9A21-5D0C8B7F1E63}", "{{11111111-2222-3333-4444-555555555555}"
        )
        self.assert_problem(broken, "app-id-matches")

    def test_a_malformed_app_id_is_caught(self) -> None:
        # The identity file itself is the malformed one: a GUID with three groups is not a GUID, and
        # Windows would use whatever it is as an uninstall key.
        broken = copy.deepcopy(identity())
        broken["app_id"] = "6B1D2A4E-7C3F-4E58-9A21"
        self.assert_problem(REAL, "app-id-shape", broken)

    def test_an_installer_that_demands_admin_is_caught(self) -> None:
        broken = REAL.replace("PrivilegesRequired=lowest", "PrivilegesRequired=admin")
        self.assert_problem(broken, "no-admin")

    def test_an_installer_that_forbids_the_choice_is_caught(self) -> None:
        broken = REAL.replace(
            "PrivilegesRequiredOverridesAllowed=dialog", "PrivilegesRequiredOverridesAllowed="
        )
        self.assert_problem(broken, "admin-by-choice")

    def test_a_32_bit_installer_is_caught(self) -> None:
        broken = REAL.replace("ArchitecturesAllowed=x64compatible", "ArchitecturesAllowed=x86")
        self.assert_problem(broken, "architecture")

    def test_an_installer_without_the_64_bit_mode_is_caught(self) -> None:
        broken = REAL.replace(
            "ArchitecturesInstallIn64BitMode=x64compatible", "ArchitecturesInstallIn64BitMode="
        )
        self.assert_problem(broken, "architecture-install")

    def test_an_old_windows_floor_is_caught(self) -> None:
        broken = REAL.replace("MinVersion=10.0.19041", "MinVersion=6.1")
        self.assert_problem(broken, "min-windows-floor")

    def test_a_floor_that_disagrees_with_the_identity_is_caught(self) -> None:
        broken = REAL.replace("MinVersion=10.0.19041", "MinVersion=10.0.22621")
        self.assert_problem(broken, "min-windows-matches")

    def test_a_missing_uninstall_icon_is_caught(self) -> None:
        broken = REAL.replace("UninstallDisplayIcon={app}\\sculper.exe", "UninstallDisplayIcon=")
        self.assert_problem(broken, "uninstall-icon")

    def test_an_uninstall_entry_without_version_is_caught(self) -> None:
        broken = REAL.replace("UninstallDisplayName={#AppName} {#AppVersion}",
                              "UninstallDisplayName={#AppName}")
        self.assert_problem(broken, "uninstall-name")

    def test_an_installer_that_ignores_running_files_is_caught(self) -> None:
        broken = REAL.replace("CloseApplications=yes", "CloseApplications=no")
        self.assert_problem(broken, "close-applications")

    def test_a_signing_tool_under_another_name_is_caught(self) -> None:
        broken = REAL.replace("SignTool={#SignToolName}", "SignTool=signtool")
        self.assert_problem(broken, "signtool-name")

    def test_a_hard_coded_version_is_caught(self) -> None:
        broken = REAL.replace(
            '#define AppVersion GetEnv("SCULPER_VERSION") != "" ? GetEnv("SCULPER_VERSION") : "0.0.0-dev"',
            '#define AppVersion "0.9.0"',
        )
        self.assert_problem(broken, "version-from-build")

    def test_a_filename_without_version_is_caught(self) -> None:
        broken = REAL.replace(
            "OutputBaseFilename={#AppName}-{#AppVersion}-setup", "OutputBaseFilename=setup"
        )
        self.assert_problem(broken, "filename-has-version")

    def test_a_silently_taken_association_is_caught(self) -> None:
        broken = REAL.replace(
            'ValueData: "{#ProgId}"; Flags: uninsdeletevalue; Tasks: associate',
            'ValueData: "{#ProgId}"; Flags: uninsdeletevalue',
        )
        self.assert_problem(broken, "association-gated")

    def test_a_checked_association_task_is_caught(self) -> None:
        broken = REAL.replace(
            'Name: "associate"; Description: "{cm:Associate}"; Flags: unchecked',
            'Name: "associate"; Description: "{cm:Associate}"',
        )
        self.assert_problem(broken, "association-unchecked")

    def test_a_missing_offer_in_open_with_is_caught(self) -> None:
        # Matched on the *effect*, not on the exact spelling: the line's value type changed once
        # (`none` writes a name without data, and "Open with" then lists nothing), and a mutation test
        # that stops matching is a test that stops testing.
        broken = "\n".join(
            line for line in REAL.splitlines()
            if not ("openwithprogids" in line.lower() and "{#ProgId}" in line)
        )
        self.assertNotEqual(broken, REAL)
        self.assert_problem(broken, "open-with-offered")

    def test_an_uninstall_that_deletes_settings_is_caught(self) -> None:
        broken = REAL.replace(
            "[UninstallDelete]\n",
            '[UninstallDelete]\nType: filesandordirs; Name: "{userappdata}\\Sculper"\n',
        )
        self.assert_problem(broken, "settings-survive")

    def test_a_hand_maintained_file_list_is_caught(self) -> None:
        broken = REAL.replace('#include "generated\\files.iss"',
                              'Source: "sculper.exe"; DestDir: "{app}"')
        self.assert_problem(broken, "files-generated")

    def test_a_missing_icon_file_is_caught(self) -> None:
        broken = REAL.replace(
            "SetupIconFile={#RepoRoot}\\branding\\logo\\sculper-appicon.ico",
            "SetupIconFile={#RepoRoot}\\branding\\logo\\does-not-exist.ico",
        )
        self.assert_problem(broken, "setupiconfile")

    def test_a_missing_language_is_caught(self) -> None:
        broken = REAL.replace('Name: "english"; MessagesFile: "compiler:Default.isl"\n', "")
        self.assert_problem(broken, "language-english")

    def test_a_missing_msix_warning_is_caught(self) -> None:
        broken = REAL.replace("function InitializeSetup(): Boolean;", "function Unused(): Boolean;")
        self.assert_problem(broken, "msix-coexistence")

    def test_a_publisher_that_disagrees_with_the_msix_is_caught(self) -> None:
        changed = copy.deepcopy(identity())
        changed["publisher_display_name"] = "Sculper GmbH"
        self.assert_problem(REAL, "publisher-matches-msix", changed)

    def test_a_broken_script_reports_several_problems(self) -> None:
        # Not one message per run: the point is to fix all of them before the next attempt.
        broken = REAL.replace("PrivilegesRequired=lowest", "PrivilegesRequired=admin")
        broken = broken.replace("CloseApplications=yes", "CloseApplications=no")
        self.assertGreaterEqual(len(problems_for(broken)), 2)


class SigningTest(unittest.TestCase):
    def test_the_command_uses_the_same_timestamp_service(self) -> None:
        command = installer.signtool_command()
        self.assertIn(sign.TIMESTAMP_URL, command)
        self.assertIn("$f", command)
        self.assertTrue(command.startswith("/Ssculper="))

    def test_the_cli_prints_it(self) -> None:
        self.assertEqual(installer.main(["--signtool-command"]), 0)


if __name__ == "__main__":
    unittest.main()
