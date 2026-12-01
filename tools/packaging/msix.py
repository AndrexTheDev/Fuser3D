# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""MSIX identity: the Package Family Name, and the manifest that has to agree with it.

Two things are easy to get wrong and expensive to discover late:

* the **Package Family Name** is derived from the publisher string, so a new signing identity
  (or a typo in the subject) is a different product to Windows: it cannot update an installed
  app and the app loses its settings. The name is computed here, not guessed.
* the manifest and ``identity.json`` drift apart, and the failure appears at upload time in a
  partner centre, not in CI.

``--check`` verifies the manifest against the identity file, the assets on disk against their
required pixel sizes, and the file association against the product promise that ``.blend``
stays ``.blend``.
"""

from __future__ import annotations

import argparse
import json
import sys
import xml.etree.ElementTree as ET
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MSIX_DIR = ROOT / "packaging" / "msix"
IDENTITY_JSON = MSIX_DIR / "identity.json"
MANIFEST = MSIX_DIR / "AppxManifest.xml"

NS = {
    "f": "http://schemas.microsoft.com/appx/manifest/foundation/windows10",
    "uap": "http://schemas.microsoft.com/appx/manifest/uap/windows10",
    "desktop": "http://schemas.microsoft.com/appx/manifest/desktop/windows10",
    "rescap": "http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities",
}

# Windows hashes the publisher and encodes the result in this alphabet - note that it drops
# i, l, o and u so the string cannot be misread.
PFN_ALPHABET = "0123456789abcdefghjkmnpqrstvwxyz"
PFN_LENGTH = 13

# Required pixel sizes, from the Microsoft asset table. A tile at the wrong size fails
# certification, and a stretched tile looks broken in the Start menu.
ASSET_SIZES: dict[str, tuple[int, int]] = {
    "StoreLogo": (50, 50),
    "Square44x44Logo": (44, 44),
    "Square150x150Logo": (150, 150),
    "Wide310x150Logo": (310, 150),
    "Square310x310Logo": (310, 310),
    "SplashScreen": (620, 300),
    "LockScreenLogo": (24, 24),
}


@dataclass(frozen=True)
class Identity:
    name: str
    publisher: str
    version: str
    architecture: str

    @property
    def family_name(self) -> str:
        return package_family_name(self.name, self.publisher)


def package_hash(publisher: str) -> str:
    """Microsoft's publisher hash: SHA-256 over UTF-16LE, first 64 bits, base32, 13 chars."""
    import hashlib

    digest = hashlib.sha256(publisher.encode("utf-16-le")).digest()[:8]
    # 64 bits do not divide by 5, so the value is padded with one zero bit on the right to
    # fill PFN_LENGTH characters exactly. Getting this wrong changes only the last character,
    # which is exactly the kind of bug that ships.
    value = int.from_bytes(digest, "big") << 1
    bits = PFN_LENGTH * 5
    return "".join(
        PFN_ALPHABET[(value >> (bits - 5 * (index + 1))) & 0x1F]
        for index in range(PFN_LENGTH)
    )


def package_family_name(name: str, publisher: str) -> str:
    return f"{name}_{package_hash(publisher)}"


def load_identity(path: Path = IDENTITY_JSON) -> tuple[dict, Identity]:
    data = json.loads(path.read_text(encoding="utf-8"))
    ident = data["identity"]
    return data, Identity(
        name=ident["name"],
        publisher=ident["publisher"],
        version=ident["version"],
        architecture=ident["processor_architecture"],
    )


def load_manifest(path: Path = MANIFEST) -> ET.ElementTree[ET.Element[str]]:
    return ET.parse(path)


PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


def png_size(path: Path) -> tuple[int, int] | None:
    """Dimensions from the PNG header, or None when the file is not a PNG.

    Eight bytes at a fixed offset, read here instead of shelled out to ImageMagick. A gate that
    needs an external program to read a header reports "not a readable PNG" on a runner that
    simply has no ImageMagick - which is exactly what happened on CI, where the seven committed
    tiles are fine and the runner is not. It also makes the message mean what it says: the file is
    not a PNG.
    """
    try:
        with path.open("rb") as handle:
            header = handle.read(24)
    except OSError:
        return None
    if len(header) < 24 or header[:8] != PNG_SIGNATURE or header[12:16] != b"IHDR":
        return None
    width = int.from_bytes(header[16:20], "big")
    height = int.from_bytes(header[20:24], "big")
    if width == 0 or height == 0:
        return None
    return width, height


def validate(config: dict, ident: Identity, tree: ET.ElementTree[ET.Element[str]]) -> list[str]:
    """Return a list of human-readable problems; empty means the package is coherent."""
    problems: list[str] = []
    root = tree.getroot()

    node = root.find("f:Identity", NS)
    if node is None:
        return ["manifest has no <Identity> element"]
    for attr, expected in (
        ("Name", ident.name),
        ("Publisher", ident.publisher),
        ("Version", ident.version),
        ("ProcessorArchitecture", ident.architecture),
    ):
        actual = node.get(attr)
        if actual != expected:
            problems.append(f"Identity {attr} is {actual!r}, identity.json says {expected!r}")

    version = node.get("Version", "")
    parts = version.split(".")
    if len(parts) != 4 or not all(p.isdigit() and int(p) < 65536 for p in parts):
        problems.append(f"Version {version!r} is not four 16-bit fields")
    elif int(parts[3]) != 0:
        # The Store rejects a non-zero revision; increments are for sideloaded updates. Keeping
        # it at 0 in the repository means "this is a candidate, the release job sets it".
        problems.append(
            f"Version {version} has a non-zero revision; Store submissions must use "
            f"Major.Minor.Build.0"
        )
    if version == "0.0.0.0":
        problems.append("Version 0.0.0.0 is reserved and cannot be uploaded")

    props = config["properties"]
    prop_node = root.find("f:Properties", NS)
    if prop_node is None:
        problems.append("manifest has no <Properties> element")
    else:
        for tag, expected in (
            ("DisplayName", props["display_name"]),
            ("PublisherDisplayName", props["publisher_display_name"]),
            ("Description", props["description"]),
        ):
            actual = (prop_node.findtext(f"f:{tag}", default="", namespaces=NS) or "").strip()
            if actual != expected:
                problems.append(f"Properties/{tag} is {actual!r}, identity.json says {expected!r}")

    app = config["application"]
    app_node = root.find("f:Applications/f:Application", NS)
    if app_node is None:
        problems.append("manifest has no <Application> element")
    else:
        for attr, expected in (
            ("Id", app["id"]),
            ("Executable", app["executable"]),
            ("EntryPoint", app["entry_point"]),
        ):
            if app_node.get(attr) != expected:
                problems.append(
                    f"Application {attr} is {app_node.get(attr)!r}, identity.json says {expected!r}"
                )

        wanted = {
            ext
            for association in config["file_associations"]
            for ext in association["extensions"]
        }
        found = {
            (node.text or "").strip()
            for node in app_node.findall(
                "f:Extensions/uap:Extension/uap:FileTypeAssociation/uap:SupportedFileTypes/uap:FileType",
                NS,
            )
        }
        missing = wanted - found
        extra = found - wanted
        if missing:
            problems.append(f"manifest does not associate {sorted(missing)}")
        if extra:
            problems.append(f"manifest associates {sorted(extra)}, which identity.json does not list")

    capabilities = {
        node.get("Name")
        for node in root.findall("f:Capabilities/rescap:Capability", NS)
    }
    if "runFullTrust" not in capabilities:
        problems.append("a Win32 desktop app in MSIX needs rescap:runFullTrust")

    family = root.find("f:Dependencies/f:TargetDeviceFamily", NS)
    expected_family = config["target_device_family"]
    if family is None:
        problems.append("manifest has no <TargetDeviceFamily>")
    else:
        for attr, key in (
            ("Name", "name"),
            ("MinVersion", "min_version"),
            ("MaxVersionTested", "max_version_tested"),
        ):
            if family.get(attr) != expected_family[key]:
                problems.append(
                    f"TargetDeviceFamily {attr} is {family.get(attr)!r}, "
                    f"identity.json says {expected_family[key]!r}"
                )

    # Assets: the manifest references files relative to the package root, on Windows with
    # backslashes. Check the pixels, not just the existence.
    asset_dir = ROOT / config["assets"]["directory"]
    for name, filename in config["assets"]["files"].items():
        path = asset_dir / filename
        expected_size = ASSET_SIZES.get(name)
        if not path.is_file():
            problems.append(f"asset {name} is missing: {config['assets']['directory']}/{filename}")
            continue
        size = png_size(path)
        if size is None:
            problems.append(f"asset {name} is not a readable PNG")
        elif expected_size and size != expected_size:
            problems.append(
                f"asset {name} is {size[0]}x{size[1]} px, Windows requires "
                f"{expected_size[0]}x{expected_size[1]}"
            )
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="validate manifest and assets")
    parser.add_argument("--print-pfn", action="store_true", help="print the Package Family Name")
    parser.add_argument(
        "--publisher",
        help="compute the package hash for an arbitrary publisher string (useful for planning)",
    )
    args = parser.parse_args(argv)

    if args.publisher is not None:
        print(f"{package_hash(args.publisher)}  (publisher hash for {args.publisher!r})")
        return 0

    config, ident = load_identity()
    if args.print_pfn or not args.check:
        print(f"Package Family Name: {ident.family_name}")
        print(f"  name      {ident.name}")
        print(f"  publisher {ident.publisher}")
        print(f"  hash      {package_hash(ident.publisher)}")
        print(f"  version   {ident.version} ({ident.architecture})")

    if args.check:
        problems = validate(config, ident, load_manifest())
        if problems:
            print("MSIX manifest does not match packaging/msix/identity.json:")
            for problem in problems:
                print(f"  - {problem}")
            return 1
        count = len(config["assets"]["files"])
        print(
            f"OK: MSIX identity consistent ({ident.name}, {count} assets, "
            f"PFN {ident.family_name})"
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
