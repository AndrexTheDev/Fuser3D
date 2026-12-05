#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""The classic installer: what can be checked about it without Windows.

`packaging/installer/setup.iss` is Inno Setup, which only compiles on Windows - and the failure modes
of an installer script are not syntax errors, they are decisions that are wrong for years:

* a **changed AppId**, which turns every update into a second installation next to the old one;
* an installer that asks for **administrator rights** before the program has ever started;
* a `.blend` association taken **silently**, which breaks the Blender compatibility this project
  promises in document 06;
* an uninstall that **deletes the user's settings** because nobody thought about it;
* a **hard-coded version** in the script, so the file names and the Add/Remove entry drift apart from
  the build;
* and two installers (MSIX and setup) that introduce themselves with **different publisher names**.

None of those need a compiler to be caught. This module parses the script, checks the properties
above against `packaging/installer/identity.json` and against the MSIX identity, generates the file
list from a real build directory, and prints the signing command the release job passes to Inno.

    python3 tools/packaging/installer.py --check
    python3 tools/packaging/installer.py --files build/bin --out packaging/installer/generated/files.iss
    python3 tools/packaging/installer.py --signtool-command

Exit: 0 consistent, 1 problems found, 2 usage or environment error.
"""

from __future__ import annotations

import argparse
import json
import sys
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
INSTALLER_DIR = ROOT / "packaging" / "installer"
SCRIPT = INSTALLER_DIR / "setup.iss"
IDENTITY = INSTALLER_DIR / "identity.json"
MSIX_IDENTITY = ROOT / "packaging" / "msix" / "identity.json"
FILES_INCLUDE = INSTALLER_DIR / "generated" / "files.iss"

sys.path.insert(0, str(ROOT / "tools" / "packaging"))
import sign  # noqa: E402  (one timestamp service for both: the installer's signing and the MSIX's)

# What the build produces. Everything except debug symbols and linker droppings ends up installed.
INSTALL_EXCLUDED_SUFFIXES = (".pdb", ".lib", ".exp", ".ilk", ".obj", ".map")
# Directories in the build that belong under their own name in the installation.
INSTALL_SUBDIRECTORIES = ("plugins", "data", "python")

MIN_WINDOWS_FLOOR = "10.0.17763"


class InstallerError(RuntimeError):
    """A usage or environment problem: no script, no identity, nothing to generate from."""


# ---------------------------------------------------------------------------------------------
# Parsing an Inno Setup script
# ---------------------------------------------------------------------------------------------


@dataclass(frozen=True)
class Entry:
    """One line of a section, as `key: value; key: value` (or `key=value` in [Setup])."""

    line: int
    fields: dict[str, str]
    raw: str

    def get(self, key: str, default: str = "") -> str:
        return self.fields.get(key.lower(), default)


@dataclass
class Script:
    setup: dict[str, str] = field(default_factory=dict)
    sections: dict[str, list[Entry]] = field(default_factory=dict)
    code: str = ""
    directives: list[str] = field(default_factory=list)
    includes: list[str] = field(default_factory=list)

    def entries(self, section: str) -> list[Entry]:
        return self.sections.get(section.lower(), [])

    def directive(self, name: str) -> str:
        """The raw `#define name ...` line, or an empty string."""
        prefix = "#define " + name
        for directive in self.directives:
            stripped = directive.strip()
            if stripped.startswith(prefix):
                return stripped
        return ""

    def resolve(self, value: str) -> str:
        """Expands `{#Name}` from the `#define`s, so a check compares what Inno would compile.

        A reference to a name the script does not define stays as it is: a check that silently turned
        an unknown define into an empty string would pass for the wrong reason.
        """
        import re

        def replace(match: "re.Match[str]") -> str:
            resolved = self.define(match.group(1))
            return resolved if resolved is not None else match.group(0)

        return re.sub(r"\{#([A-Za-z0-9_]+)\}", replace, value)

    def define(self, name: str) -> str | None:
        """The value of a `#define name "value"` line, without the quotes."""
        for directive in self.directives:
            stripped = directive.strip()
            if not stripped.startswith("#define "):
                continue
            rest = stripped[len("#define ") :].strip()
            parts = rest.split(None, 1)
            if parts and parts[0] == name and len(parts) == 2:
                value = parts[1].strip()
                if value.startswith('"') and value.endswith('"') and len(value) >= 2:
                    return value[1:-1]
                return value
        return None


def _strip_comment(text: str) -> str:
    """Drops a whole-line `;` comment.

    Inno Setup's semicolon is a comment marker at the *start* of a line and a field separator in the
    middle of one - `Root: HKA; Subkey: ...` is one line with two fields, not a line with a comment.
    Treating it like C++ swallowed every field after the first and made three of these checks pass on
    an empty section instead of failing loudly.
    """
    return "" if text.lstrip().startswith(";") else text


def _split_fields(body: str) -> dict[str, str]:
    """`Source: "a;b"; DestDir: "{app}"` -> {"source": '"a;b"', "destdir": '"{app}"'}."""
    fields: dict[str, str] = {}
    quoted = False
    current = ""
    parts: list[str] = []
    for character in body:
        if character == '"':
            quoted = not quoted
            current += character
        elif character == ";" and not quoted:
            parts.append(current)
            current = ""
        else:
            current += character
    parts.append(current)
    for part in parts:
        if ":" not in part:
            continue
        key, _, value = part.partition(":")
        key = key.strip().lower()
        if key:
            fields[key] = value.strip()
    return fields


def parse(text: str) -> Script:
    script = Script()
    section: str | None = None
    code_lines: list[str] = []
    for number, raw_line in enumerate(text.splitlines(), start=1):
        line = _strip_comment(raw_line).strip()
        if not line:
            continue
        if line.startswith("#include"):
            target = line[len("#include") :].strip().strip('"')
            if target:
                script.includes.append(target)
            continue
        if line.startswith("#"):
            script.directives.append(line)
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1].strip().lower()
            code_lines = []
            script.sections.setdefault(section, [])
            continue
        if section is None:
            continue
        if section == "code":
            code_lines.append(raw_line)
            script.code = "\n".join(code_lines)
            continue
        if section in ("setup", "custommessages", "messages"):
            key, _, value = line.partition("=")
            if key.strip():
                script.setup[key.strip().lower()] = value.strip()
                script.sections[section].append(
                    Entry(number, {key.strip().lower(): value.strip()}, line)
                )
            continue
        script.sections[section].append(Entry(number, _split_fields(line), line))
    return script


# ---------------------------------------------------------------------------------------------
# The file list
# ---------------------------------------------------------------------------------------------


def collect_files(root: Path) -> list[str]:
    """Every file that belongs in the installation, as paths relative to `root`, sorted."""
    if not root.is_dir():
        raise InstallerError(f"no build directory at {root}")
    found: list[str] = []
    for path in sorted(root.rglob("*")):
        if not path.is_file():
            continue
        if path.suffix.lower() in INSTALL_EXCLUDED_SUFFIXES:
            continue
        found.append(path.relative_to(root).as_posix())
    if not found:
        raise InstallerError(f"{root} contains no files to install")
    return found


def destination_for(relative: str) -> str:
    """Where a file goes: `plugins/foo.dll` -> `{app}\\plugins`, everything else -> `{app}`."""
    parts = relative.split("/")
    if len(parts) > 1 and parts[0] in INSTALL_SUBDIRECTORIES:
        return "{app}\\" + parts[0]
    return "{app}"


def files_section(paths: list[str]) -> str:
    """The `[Files]` include Inno Setup reads. One line per file: what is installed is visible."""
    lines = [
        "; Generated by tools/packaging/installer.py --files - do not edit.",
        "; One line per file: an installation that silently differs from the build is a support case.",
        "",
    ]
    for relative in paths:
        windows_path = relative.replace("/", "\\")
        lines.append(
            f'Source: "{{#FileRoot}}\\{windows_path}"; DestDir: "{destination_for(relative)}"; '
            "Flags: ignoreversion"
        )
    return "\n".join(lines) + "\n"


# ---------------------------------------------------------------------------------------------
# The checks
# ---------------------------------------------------------------------------------------------


@dataclass(frozen=True)
class Problem:
    check: str
    message: str


def load_json(path: Path) -> dict:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except FileNotFoundError as error:
        raise InstallerError(f"missing {path.relative_to(ROOT)}") from error
    except json.JSONDecodeError as error:
        raise InstallerError(f"{path.relative_to(ROOT)} is not valid JSON: {error}") from error


def _guid(text: str) -> bool:
    """8-4-4-4-12 hexadecimal, upper or lower case - the shape Windows requires for an AppId."""
    groups = text.strip("{}").split("-")
    if len(groups) != 5:
        return False
    sizes = (8, 4, 4, 4, 12)
    return all(len(group) == size for group, size in zip(groups, sizes, strict=True)) and all(
        all(character in "0123456789abcdefABCDEF" for character in group) for group in groups
    )


def _version_at_least(text: str, floor: str) -> bool:
    def parts(value: str) -> tuple[int, ...]:
        numbers: list[int] = []
        for piece in value.split("."):
            try:
                numbers.append(int(piece))
            except ValueError:
                numbers.append(0)
        return tuple(numbers)

    left, right = parts(text), parts(floor)
    width = max(len(left), len(right))
    return left + (0,) * (width - len(left)) >= right + (0,) * (width - len(right))


def check(script: Script, identity: dict, msix_identity: dict) -> list[Problem]:
    problems: list[Problem] = []
    setup = script.setup

    def expect(condition: bool, name: str, message: str) -> None:
        if not condition:
            problems.append(Problem(name, message))

    # 1. The uninstall key. Changing it is the one mistake that cannot be repaired by a later release.
    app_id = identity.get("app_id", "")
    expect(_guid(app_id), "app-id-shape", f"identity.json: {app_id!r} is not a GUID")
    resolved_app_id = script.resolve(setup.get("appid", "")).strip()
    expect(
        resolved_app_id.strip("{}") == app_id,
        "app-id-matches",
        f"[Setup] AppId {setup.get('appid', '(missing)')} -> {resolved_app_id!r} "
        f"does not match identity.json ({app_id})",
    )

    # 2. No administrator by default, but the choice is offered.
    expect(
        setup.get("privilegesrequired", "").lower() == "lowest",
        "no-admin",
        f"PrivilegesRequired is {setup.get('privilegesrequired', '(missing)')}, expected lowest",
    )
    expect(
        "dialog" in setup.get("privilegesrequiredoverridesallowed", "").lower(),
        "admin-by-choice",
        "PrivilegesRequiredOverridesAllowed does not contain 'dialog': the user cannot choose",
    )

    # 3. 64-bit only, and old Windows gets a clear refusal instead of a broken installation.
    expect(
        "x64compatible" in setup.get("architecturesallowed", "").lower(),
        "architecture",
        f"ArchitecturesAllowed is {setup.get('architecturesallowed', '(missing)')}",
    )
    expect(
        "x64compatible" in setup.get("architecturesinstallin64bitmode", "").lower(),
        "architecture-install",
        "ArchitecturesInstallIn64BitMode is missing: the app would land in the 32-bit view",
    )
    minimum = setup.get("minversion", "")
    expect(
        minimum == identity.get("min_windows", ""),
        "min-windows-matches",
        f"MinVersion {minimum!r} does not match identity.json ({identity.get('min_windows')!r})",
    )
    expect(
        _version_at_least(minimum, MIN_WINDOWS_FLOOR),
        "min-windows-floor",
        f"MinVersion {minimum!r} is below {MIN_WINDOWS_FLOOR}",
    )

    # 4. Uninstall entry: users have to find it, and it has to have an icon.
    expect(
        setup.get("uninstalldisplayicon", "").lower().startswith("{app}"),
        "uninstall-icon",
        "UninstallDisplayIcon does not point into {app}",
    )
    expect(
        "appversion" in setup.get("uninstalldisplayname", "").lower(),
        "uninstall-name",
        "UninstallDisplayName does not contain the version",
    )
    expect(
        setup.get("closeapplications", "").lower() == "yes",
        "close-applications",
        "CloseApplications is not 'yes': a running editor leaves half-replaced files behind",
    )

    # 5. Signing: the name has to match identity.json, and the tool definition we emit has to be the
    #    one sign.py already uses - one timestamp service, not two.
    expect(
        script.resolve(setup.get("signtool", "")).strip().strip('"') ==
        identity.get("sign_tool_name", ""),
        "signtool-name",
        f"SignTool {setup.get('signtool', '(missing)')} does not match identity.json",
    )
    command = signtool_command()
    expect(
        sign.TIMESTAMP_URL in command,
        "signtool-timestamp",
        "the emitted signtool command does not use sign.py's timestamp service",
    )

    # 6. The version has to come from the build, not from the script.
    # The *AppVersion* define has to read the environment. Checking the whole script for "GetEnv"
    # passed once the signing switch started using one, which is exactly the kind of accident a
    # mutation test exists to expose.
    app_version_define = script.directive("AppVersion")
    expect(
        "getenv" in app_version_define.lower() and "sculper_version" in app_version_define.lower(),
        "version-from-build",
        "the AppVersion define does not read SCULPER_VERSION: a hard-coded version drifts from the build",
    )
    expect(
        "{#AppVersion}" in setup.get("outputbasefilename", "") or
        "#appversion" in setup.get("outputbasefilename", "").lower(),
        "filename-has-version",
        "OutputBaseFilename does not contain the version",
    )

    # 7. The .blend association is offered, never taken silently.
    association = identity.get("file_association", {})
    prog_id = association.get("prog_id", "")
    extension = association.get("extension", "")
    associates = [
        entry for entry in script.entries("Registry")
        if script.resolve(entry.get("subkey", "")).strip('"').lower().endswith(extension.lower())
        and script.resolve(entry.get("valuename", "")).strip('"') == ""
        and script.resolve(entry.get("valuedata", "")).strip('"') == prog_id
    ]
    expect(
        bool(associates),
        "association-present",
        f"no [Registry] entry makes {prog_id} the handler for {extension}",
    )
    for entry in associates:
        expect(
            "associate" in entry.get("tasks", "").lower(),
            "association-gated",
            f"[Registry] line {entry.line} takes {extension} without asking (no 'Tasks: associate')",
        )
    task = [
        entry for entry in script.entries("Tasks")
        if entry.get("name", "").strip('"') == "associate"
    ]
    expect(bool(task), "association-task", "no [Tasks] entry named 'associate'")
    for entry in task:
        expect(
            "unchecked" in entry.get("flags", "").lower(),
            "association-unchecked",
            "the 'associate' task is not unchecked: the association would be taken by default",
        )
    open_with = [
        entry for entry in script.entries("Registry")
        if "openwithprogids" in script.resolve(entry.get("subkey", "")).lower()
        and script.resolve(entry.get("valuename", "")).strip('"') == prog_id
    ]
    expect(
        bool(open_with),
        "open-with-offered",
        "the association is not offered through OpenWithProgids",
    )

    # 8. Uninstall keeps the user's settings.
    for entry in script.entries("UninstallDelete"):
        target = entry.get("name", "").lower() + entry.get("type", "").lower()
        expect(
            "userappdata" not in target and "localappdata" not in target,
            "settings-survive",
            f"[UninstallDelete] line {entry.line} touches the user's settings",
        )
    expect(
        identity.get("keeps_user_settings_on_uninstall", False) is True,
        "settings-documented",
        "identity.json does not promise that settings survive the uninstall",
    )

    # 9. The file list is generated, not typed.
    expect(
        any(path.replace("\\", "/").endswith("generated/files.iss") for path in script.includes),
        "files-generated",
        "[Files] does not include generated/files.iss: the list would be maintained by hand",
    )

    # 10. The files the script points at have to exist in the repository.
    for directive in ("setupiconfile", "licensefile"):
        value = setup.get(directive, "")
        if not value:
            problems.append(Problem(directive, f"{directive} is missing"))
            continue
        relative = value.replace("{#RepoRoot}\\", "").replace("\\", "/")
        if not (ROOT / relative).is_file():
            problems.append(Problem(directive, f"{directive} points at a missing file: {relative}"))

    # 11. Two languages, and the MSIX and the setup say the same name.
    languages = " ".join(entry.get("name", "") for entry in script.entries("Languages"))
    for language in ("german", "english"):
        expect(
            language in languages,
            f"language-{language}",
            f"the [Languages] section does not offer {language}",
        )
    expect(
        identity.get("publisher_display_name", "") ==
        msix_identity.get("properties", {}).get("publisher_display_name", ""),
        "publisher-matches-msix",
        "identity.json and the MSIX identity disagree about the publisher's display name",
    )

    # 12. The coexistence dialog with an MSIX installation is in the code.
    expect(
        "msixpresent" in script.code.lower() and "initializesetup" in script.code.lower(),
        "msix-coexistence",
        "the script has no InitializeSetup that warns about an existing MSIX installation",
    )
    return problems


# ---------------------------------------------------------------------------------------------
# Signing
# ---------------------------------------------------------------------------------------------


def signtool_command(signtool: str = r"C:\Program Files (x86)\Windows Kits\10\bin\x64\signtool.exe",
                     certificate: str = "%SCULPER_PFX%") -> str:
    """The `/S<name>=...` argument Inno Setup expects, with Inno's own `$q`/`$f` placeholders.

    `$f` is the file Inno wants signed, `$q` is a quote - Inno expands both. The timestamp service is
    taken from `sign.py` so that the MSIX and the installer are timestamped by the same clock.
    """
    return (
        f"/Ssculper=$q{signtool}$q sign /fd SHA256 /tr {sign.TIMESTAMP_URL} /td SHA256 "
        f"/f $q{certificate}$q $f"
    )


# ---------------------------------------------------------------------------------------------
# Command line
# ---------------------------------------------------------------------------------------------


def report(problems: list[Problem], stream=sys.stdout) -> None:
    if not problems:
        print("OK: the installer script holds every property it promises", file=stream)
        return
    for problem in problems:
        print(f"  {problem.check:<22} {problem.message}", file=stream)


def run_check() -> int:
    if not SCRIPT.is_file():
        raise InstallerError(f"missing {SCRIPT.relative_to(ROOT)}")
    identity = load_json(IDENTITY)
    msix_identity = load_json(MSIX_IDENTITY)
    script = parse(SCRIPT.read_text(encoding="utf-8"))
    problems = check(script, identity, msix_identity)
    report(problems)
    return 0 if not problems else 1


def run_files(root: Path, out: Path) -> int:
    paths = collect_files(root)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(files_section(paths), encoding="utf-8")
    subdirectories = sorted({destination_for(path) for path in paths})
    print(f"wrote {out}: {len(paths)} file(s) into {len(subdirectories)} director(ies)")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="verify the script's invariants")
    parser.add_argument("--files", type=Path, help="build directory to generate the file list from")
    parser.add_argument("--out", type=Path, default=FILES_INCLUDE, help="where to write the include")
    parser.add_argument("--signtool-command", action="store_true",
                        help="print the /S argument that signs the output")
    args = parser.parse_args(argv)

    if not args.check and args.files is None and not args.signtool_command:
        parser.print_help()
        return 2
    try:
        if args.signtool_command:
            print(signtool_command())
        if args.files is not None:
            run_files(args.files, args.out)
        if args.check:
            return run_check()
    except InstallerError as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
