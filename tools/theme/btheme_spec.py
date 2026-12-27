# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Parse Blender's theme DNA (`DNA_theme_types.h`) into a checked field inventory.

Why parse the header instead of exporting a theme from a running Blender: the header *is*
the authoritative definition of `bTheme`, pinned to a commit, and it can be read without a
build. An export tells you the XML nesting, which this does not claim to know - that part
still needs the reference build in M1 (see tools/theme/README.md).

The parser deliberately handles only what this header actually contains: plain C structs,
multi-variable declarations, fixed-size arrays and nested struct types. It refuses anything
it does not understand instead of guessing, because a silently dropped field is a colour
that will never be applied.
"""

from __future__ import annotations

import json
import re
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_SOURCE = ROOT / "sdna" / "upstream" / "DNA_theme_types.h"
DEFAULT_OUTPUT = ROOT / "sdna" / "btheme-5.2.json"
MANIFEST = ROOT / "sdna" / "upstream" / "manifest.json"

STRUCT_RE = re.compile(r"typedef\s+struct\s+(\w+)\s*\{(.*?)\}\s*(\w+)\s*;", re.S)
# "type name1[a], name2[b];" - the type may contain spaces ("unsigned char")
DECL_RE = re.compile(
    r"^(?P<type>[A-Za-z_][\w\s]*?)\s+(?P<names>\w+(\[[^\]]*\])?(\s*,\s*\w+(\[[^\]]*\])?)*)\s*;$"
)
NAME_RE = re.compile(r"(?P<name>\w+)(?:\[(?P<array>[^\]]*)\])?")

PADDING_PREFIX = "_pad"


class ParseError(RuntimeError):
    """Raised for anything the parser does not understand; never silently ignored."""


@dataclass(frozen=True)
class FieldEntry:
    name: str
    type: str
    array: int | None
    kind: str  # color | float | int | string | struct | padding | pointer


@dataclass
class Spec:
    """A parsed theme DNA file."""

    structs: dict[str, list[FieldEntry]]
    root: str
    order: list[str] = field(default_factory=list)

    def leaves(self, *, include_padding: bool = False) -> dict[str, FieldEntry]:
        """Flatten nested structs into full paths, e.g. ``tui.wcol_regular.outline``.

        Arrays of structs (``tarm[20]``) produce one path with a ``[]`` marker: the fields
        are identical for every element, so repeating them 20 times would only inflate the
        file and every diff.
        """
        out: dict[str, FieldEntry] = {}
        seen: set[str] = set()

        def walk(struct_name: str, prefix: str, depth: int) -> None:
            if depth > 8:
                raise ParseError(f"nesting too deep at {prefix} ({struct_name})")
            entries = self.structs.get(struct_name)
            if entries is None:
                raise ParseError(f"unknown struct {struct_name!r} referenced by {prefix}")
            key = f"{prefix}:{struct_name}"
            if key in seen:
                return
            seen.add(key)
            for entry in entries:
                if entry.kind in ("padding", "pointer") and not include_padding:
                    continue
                path = f"{prefix}{entry.name}"
                if entry.array and entry.kind == "struct":
                    path = f"{path}[]"
                if entry.kind == "struct":
                    walk(entry.type, f"{path}.", depth + 1)
                else:
                    out[path] = entry
            seen.discard(key)

        walk(self.root, "", 0)
        return out

    def color_paths(self) -> dict[str, FieldEntry]:
        """Every leaf that holds an RGBA colour - the fields a theme actually sets."""
        return {path: e for path, e in self.leaves().items() if e.kind == "color"}


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    return text


def _parse_array(raw: str | None) -> int | None:
    if raw is None:
        return None
    raw = raw.strip()
    if not raw:
        return None
    # After comment stripping, "/*MAX_NAME*/ 64" becomes " 64"; anything else is arithmetic
    # or a macro we refuse to guess about.
    digits = re.sub(r"\s+", "", raw)
    if not digits.isdigit():
        raise ParseError(f"unsupported array size {raw!r}")
    return int(digits)


def _classify(name: str, type_name: str, array: int | None, struct_names: set[str]) -> str:
    if name.startswith(PADDING_PREFIX):
        return "padding"
    if type_name in struct_names:
        return "struct"
    if type_name in ("char", "unsigned char"):
        if array == 4:
            return "color"
        return "string" if array else "int"
    if type_name in ("float", "double"):
        return "float"
    if type_name in ("short", "int", "unsigned int", "unsigned short", "int64_t"):
        return "int"
    raise ParseError(f"unsupported type {type_name!r} for field {name!r}")


def _statements(body: str) -> list[str]:
    """Split a struct body into complete declarations, joining wrapped lines."""
    statements: list[str] = []
    buffer = ""
    for raw_line in body.splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue
        buffer = f"{buffer} {line}".strip() if buffer else line
        if buffer.endswith(";"):
            statements.append(" ".join(buffer.split()))
            buffer = ""
    if buffer:
        raise ParseError(f"unterminated declaration: {buffer!r}")
    return statements


def parse(text: str, *, root: str = "bTheme") -> Spec:
    clean = strip_comments(text)
    raw_structs: dict[str, str] = {}
    for match in STRUCT_RE.finditer(clean):
        name, body, alias = match.group(1), match.group(2), match.group(3)
        if name != alias:
            raise ParseError(f"typedef alias mismatch for {name} vs {alias}")
        raw_structs[name] = body
    if root not in raw_structs:
        raise ParseError(f"root struct {root} not found in source")

    struct_names = set(raw_structs)
    structs: dict[str, list[FieldEntry]] = {}
    for name, body in raw_structs.items():
        entries: list[FieldEntry] = []
        # Declarations may continue over several lines ("unsigned char keyframe[4],\n
        # keyframe_extreme[4];"). Join them into one logical statement before parsing;
        # splitting on ';' is exact because the header contains no function pointers here.
        for statement in _statements(body):
            if "*" in statement:
                # Linked-list pointers (``struct uiFont *next, *prev;``) are runtime state,
                # not theme data. Record them so the inventory stays complete, but no theme
                # value will ever be written to them.
                for decl in statement.split(";")[0].split(","):
                    parsed = NAME_RE.search(decl.split("*")[-1].strip())
                    if not parsed:
                        raise ParseError(f"cannot parse pointer declarator {decl!r} in {name}")
                    entries.append(
                        FieldEntry(
                            name=parsed.group("name"),
                            type="pointer",
                            array=None,
                            kind="pointer",
                        )
                    )
                continue
            declaration = DECL_RE.match(statement)
            if not declaration:
                raise ParseError(f"cannot parse declaration in {name}: {statement!r}")
            type_name = " ".join(declaration.group("type").split())
            for raw_decl in declaration.group("names").split(","):
                decl = raw_decl.strip()
                if not decl:
                    continue
                parsed = NAME_RE.fullmatch(decl)
                if not parsed:
                    raise ParseError(f"cannot parse declarator {decl!r} in {name}")
                array = _parse_array(parsed.group("array"))
                field_name = parsed.group("name")
                entries.append(
                    FieldEntry(
                        name=field_name,
                        type=type_name,
                        array=array,
                        kind=_classify(field_name, type_name, array, struct_names),
                    )
                )
        structs[name] = entries
    return Spec(structs=structs, root=root, order=list(raw_structs))


def to_json(spec: Spec, upstream: dict) -> dict:
    return {
        "schema": 1,
        "comment": (
            "Generated by tools/theme/extract_btheme.py from the vendored upstream header. "
            "Do not edit: run the tool. Field order matches the C declaration order."
        ),
        "root": spec.root,
        "upstream": upstream,
        "structs": {
            name: [
                {
                    "name": e.name,
                    "type": e.type,
                    "kind": e.kind,
                    **({"array": e.array} if e.array is not None else {}),
                }
                for e in spec.structs[name]
            ]
            for name in spec.order
        },
    }


def from_json(data: dict) -> Spec:
    structs = {
        name: [
            FieldEntry(
                name=e["name"],
                type=e["type"],
                array=e.get("array"),
                kind=e["kind"],
            )
            for e in entries
        ]
        for name, entries in data["structs"].items()
    }
    return Spec(structs=structs, root=data["root"], order=list(data["structs"]))


def load(path: Path = DEFAULT_OUTPUT) -> Spec:
    return from_json(json.loads(path.read_text(encoding="utf-8")))


def upstream_metadata(source: Path = DEFAULT_SOURCE, root: Path = ROOT) -> dict:
    """Provenance for the vendored header: which upstream file, which hash.

    `root` exists so tests can run against a temporary tree; the manifest lookup must not
    assume the repository the module happens to live in.
    """
    import hashlib

    data = source.read_bytes()
    try:
        relative = source.relative_to(root).as_posix()
    except ValueError:
        relative = str(source)
    meta = {
        "bytes": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
    }
    manifest_path = root / "sdna" / "upstream" / "manifest.json"
    if manifest_path.is_file():
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        entry = next(
            (f for f in manifest.get("files", []) if f.get("path") == relative),
            None,
        )
        if entry:
            for key in ("project", "tag", "commit", "path", "blob_sha1"):
                if key in entry:
                    meta[key] = entry[key]
    return meta
