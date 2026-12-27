#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compute the real memory layout of the pinned theme DNA, with a C compiler as witness.

`sdna/btheme-5.2.json` says *which* fields exist. It cannot say where they sit: offsets depend
on alignment, pointer width and padding, and the only authority on those is a compiler reading
the actual header. So this tool writes a tiny C program that includes the vendored
`DNA_theme_types.h` and prints `sizeof` and `offsetof` for every struct and member, compiles it,
runs it, and commits the result as `sdna/layout-theme-5.2.5-lp64.json`.

Why this matters: when Sculper writes a theme into a `.blend`, the bytes have to land exactly
where Blender's own `bTheme` expects them. A wrong offset is not an error message, it is a
status-bar colour bleeding into a toolbar ten minutes into a session.

ABI note: the reference is LP64 (Linux x86-64, Windows x64, macOS arm64). `--ramp` on a 32-bit
target is not modelled; Blender has not shipped one in years and pretending to check it would
be theatre.

Usage
    sdna_layout.py                     # regenerate the reference
    sdna_layout.py --check             # CI: committed reference == fresh probe
    sdna_layout.py --struct bTheme     # print one struct's layout
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HEADER = ROOT / "sdna" / "upstream" / "DNA_theme_types.h"
OUTPUT = ROOT / "sdna" / "layout-theme-5.2.5-lp64.json"
MANIFEST = ROOT / "sdna" / "upstream" / "manifest.json"

STRUCT_RE = re.compile(r"typedef\s+struct\s+(?:\w+\s*)?\{(.*?)\}\s*(\w+)\s*;", re.S)
COMMENT_RE = re.compile(r"/\*.*?\*/|//[^\n]*", re.S)


# C scalar sizes on LP64. An explicit table, not a guess: DNA uses a small fixed vocabulary,
# and an unknown type means the parser lost track of a declaration.
SCALAR_SIZES: dict[str, int] = {
    "char": 1,
    "unsigned char": 1,
    "signed char": 1,
    "short": 2,
    "unsigned short": 2,
    "int": 4,
    "unsigned int": 4,
    "float": 4,
    "double": 8,
    "long": 8,
    "unsigned long": 8,
    "long long": 8,
    "unsigned long long": 8,
}


class LayoutError(RuntimeError):
    pass


@dataclass(frozen=True)
class Member:
    name: str          # bare member name, e.g. "wcol_regular" or "x" of "float x[3]"
    type: str          # declared type without array suffix, e.g. "float", "uiWidgetColors"
    pointer: bool
    array: int | None
    raw: str           # the declaration as written, for error messages


@dataclass(frozen=True)
class Struct:
    name: str
    members: tuple[Member, ...]


def strip_comments(text: str) -> str:
    return COMMENT_RE.sub(" ", text)


def _split_statements(body: str) -> list[str]:
    """Split a struct body into C statements on ';' - DNA headers contain no function bodies."""
    return [part.strip() for part in body.split(";") if part.strip()]


def _split_declarators(statement: str) -> list[str]:
    """Split "struct uiFont *next, *prev" into its declarators, ignoring commas in brackets."""
    parts: list[str] = []
    depth = 0
    current = ""
    for char in statement:
        if char in "[(":
            depth += 1
        elif char in "])":
            depth -= 1
        if char == "," and depth == 0:
            parts.append(current)
            current = ""
        else:
            current += char
    parts.append(current)
    return [part.strip() for part in parts if part.strip()]


def _declarator_parts(declarator: str, struct: str) -> tuple[str, bool, int | None]:
    """Name, pointer-ness and array length of one declarator.

    Function pointers are refused rather than guessed: a wrong offset is worse than a stop.
    """
    bare = declarator.strip()
    if "(" in bare.replace("[", "").replace("]", ""):
        raise LayoutError(f"{struct}: function pointers are not modelled ({declarator!r})")
    depth = 0
    for char in bare:
        depth += char == "["
        depth -= char == "]"
    if depth:
        raise LayoutError(f"{struct}: unbalanced brackets in {declarator!r}")
    array = None
    match = re.search(r"\[\s*(\d+)\s*\]$", bare)
    if match:
        array = int(match.group(1))
        bare_no_array = bare[: match.start()]
    else:
        bare_no_array = bare
    pointer = "*" in bare_no_array
    name_match = re.search(r"([A-Za-z_]\w*)\s*$", bare_no_array)
    if not name_match:
        raise LayoutError(f"{struct}: cannot parse declarator {declarator!r}")
    return name_match.group(1), pointer, array


def _declaration_type(statement: str, struct: str) -> str:
    """The type of a statement: everything before the first declarator."""
    first = _split_declarators(statement)[0]
    name, pointer, array = _declarator_parts(first, struct)
    head = first.strip()
    # Strip the declarator (with its '*' and array suffix) off the end.
    head = re.sub(
        r"\*?\b" + re.escape(name) + r"\b(?:\[\s*\d*\s*\])?\s*$", "", head
    ).strip()
    declared = " ".join(head.split()).removesuffix("*").strip()
    return declared + (" *" if pointer else "")


def not_serialized_structs(text: str) -> set[str]:
    """Structs Blender's makesdna deliberately skips.

    Two `#` markers on their own lines before a struct definition mean "do not serialise this" -
    `dna_parse.cc` says so: "`# #` markers in the source flag the next struct definition to be
    skipped". `uiFont` is such a struct: it has a C layout, but it never appears in a `.blend`, so
    a reference that treats it as DNA would promise something the file format does not contain.
    """
    pattern = re.compile(
        r"^#[ \t]*$\s*^#[ \t]*$\s*(?:/\*.*?\*/\s*)*?(?:typedef\s+struct\b[^{]*?\{.*?\}\s*(\w+)\s*;)",
        re.S | re.M,
    )
    return {match.group(1) for match in pattern.finditer(text)}


def parse_structs(text: str) -> dict[str, Struct]:
    """Extract struct name and member names. Layout is *not* computed here: the compiler is."""
    structs: dict[str, Struct] = {}
    for body, name in STRUCT_RE.findall(strip_comments(text)):
        members: list[Member] = []
        for statement in _split_statements(body):
            declarators = _split_declarators(statement)
            # "struct uiFont *next, *prev": the first declarator carries the type, the rest
            # inherit it.
            declared = _declaration_type(statement, name)
            for declarator in declarators:
                member_name, pointer, array = _declarator_parts(declarator, name)
                base = declared.removesuffix(" *") if pointer else declared
                members.append(
                    Member(name=member_name, type=base.strip(), pointer=pointer, array=array,
                           raw=statement)
                )
        structs[name] = Struct(name=name, members=tuple(members))
    if not structs:
        raise LayoutError(f"no structs found in {HEADER.name}")
    return structs


def probe_source(
    structs: dict[str, Struct],
    *,
    include: str | None = "DNA_theme_types.h",
    extra_source: str = "",
) -> str:
    lines = [
        "/* generated by tools/compat/sdna_layout.py - do not edit */",
        "#include <stdio.h>",
        "#include <stddef.h>",
    ]
    if include:
        lines.append(f'#include "{include}"')
    if extra_source:
        lines += ["", extra_source.strip()]
    lines += [
        "",
        "int main(void)",
        "{",
        '  printf("abi %zu\\n", sizeof(void *));',
    ]
    for struct in structs.values():
        lines.append(f'  printf("struct {struct.name} %zu\\n", sizeof({struct.name}));')
        for member in struct.members:
            # sizeof on the member expression, not on the type: it covers arrays and nested
            # structs without this tool needing to understand either.
            lines.append(
                f'  printf("field {struct.name} {member.name} %zu %zu\\n",'
                f' offsetof({struct.name}, {member.name}),'
                f' sizeof((({struct.name} *)0)->{member.name}));'
            )
    lines += ["  return 0;", "}", ""]
    return "\n".join(lines)


def compile_and_run(source: str, *, cc: str | None = None) -> str:
    compiler = cc or os.environ.get("CC") or shutil.which("gcc") or shutil.which("cc")
    if not compiler:
        raise LayoutError("no C compiler found (need gcc or cc)")
    with tempfile.TemporaryDirectory() as tmp:
        c_file = Path(tmp) / "probe.c"
        binary = Path(tmp) / "probe"
        c_file.write_text(source, encoding="utf-8")
        try:
            build = subprocess.run(
                [compiler, "-std=c11", "-O0", "-I", str(HEADER.parent),
                 "-o", str(binary), str(c_file)],
                capture_output=True, text=True,
                check=False,
            )
        except OSError as error:
            raise LayoutError(f"cannot run {compiler!r}: {error}") from error
        if build.returncode != 0:
            raise LayoutError(f"probe did not compile:\n{build.stderr.strip()[:2000]}")
        run = subprocess.run([str(binary)], capture_output=True, text=True, check=False)
        if run.returncode != 0:
            raise LayoutError(f"probe exited {run.returncode}: {run.stderr.strip()[:2000]}")
        return run.stdout


def parse_probe(stdout: str) -> tuple[int, dict[str, dict]]:
    pointer_size = None
    structs: dict[str, dict] = {}
    for line in stdout.splitlines():
        parts = line.split()
        if not parts:
            continue
        if parts[0] == "abi":
            pointer_size = int(parts[1])
        elif parts[0] == "struct":
            structs[parts[1]] = {"size": int(parts[2]), "fields": []}
        elif parts[0] == "field":
            _, struct_name, member, offset, size = parts
            structs[struct_name]["fields"].append(
                {"name": member, "offset": int(offset), "size": int(size)}
            )
    if pointer_size is None:
        raise LayoutError("probe printed no ABI line")
    return pointer_size, structs


def header_digest() -> dict:
    data = HEADER.read_bytes()
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    entry = next(
        (f for f in manifest["files"] if Path(f["path"]).name == HEADER.name), None
    )
    digest = {
        "file": str(HEADER.relative_to(ROOT)),
        "sha256": hashlib.sha256(data).hexdigest(),
        "bytes": len(data),
    }
    if entry:
        digest["upstream"] = {
            "project": entry["project"],
            "tag": entry["tag"],
            "commit": entry["commit"],
            "blob_sha1": entry["blob_sha1"],
        }
    return digest


def build_reference(*, cc: str | None = None) -> dict:
    header_text = HEADER.read_text(encoding="utf-8")
    structs = parse_structs(header_text)
    not_serialized = not_serialized_structs(header_text)
    pointer_size, layout = parse_probe(compile_and_run(probe_source(structs), cc=cc))
    # The probe and the parser must agree about which structs exist: a struct that the C
    # compiler knows and this tool does not would be silently unverified.
    missing = set(structs) - set(layout)
    if missing:
        raise LayoutError(f"probe did not report: {sorted(missing)}")
    ordered: dict[str, dict] = {}
    for name in sorted(layout):
        by_name = {field["name"]: field for field in layout[name]["fields"]}
        fields = []
        for member in structs[name].members:
            probed = by_name.get(member.name)
            if probed is None:
                raise LayoutError(f"{name}.{member.name} missing from the probe output")
            fields.append(
                {
                    "name": member.name,
                    "type": member.type,
                    "offset": probed["offset"],
                    "size": probed["size"],
                    **({"pointer": True} if member.pointer else {}),
                    **({"array": member.array} if member.array else {}),
                }
            )
        entry: dict = {"size": layout[name]["size"], "fields": fields}
        if name in not_serialized:
            entry["serialized"] = False
            entry["reason"] = (
                "upstream marks this struct with `# #`, which makesdna skips: it has a C layout "
                "but is never written to a .blend"
            )
        ordered[name] = entry

    _validate(ordered, pointer_size)

    for name, entry in ordered.items():
        previous_end = 0
        for field in entry["fields"]:
            if field["offset"] < previous_end:
                raise LayoutError(
                    f"{name}.{field['name']} overlaps the previous member: this header uses "
                    f"anonymous unions or bitfields, which this tool does not model"
                )
            previous_end = field["offset"] + field["size"]
        if entry["fields"] and previous_end > entry["size"]:
            raise LayoutError(f"{name}: members exceed sizeof({name})")
    return {
        "schema": 1,
        "comment": (
            "Memory layout of the pinned theme DNA, measured by compiling a probe with gcc and "
            "reading sizeof/offsetof. Regenerate with tools/compat/sdna_layout.py."
        ),
        "abi": {
            "model": "lp64",
            "pointer_size": pointer_size,
            "endianness": sys.byteorder,
            "assumed_targets": ["linux-x86_64", "windows-x64", "macos-arm64"],
        },
        "header": header_digest(),
        "structs": ordered,
    }


def _validate(layout: dict[str, dict], pointer_size: int) -> None:
    """Cross-check the compiler's numbers against the declarations.

    Two independent descriptions of the same header have to agree: the compiler's sizeof, and
    the parser's types and array lengths. If they do not, one of them is wrong and a committed
    layout would be a confident lie.
    """
    scalar: dict[str, int] = {}
    for entry in layout.values():
        for field in entry["fields"]:
            if field.get("pointer"):
                if field["size"] != pointer_size:
                    raise LayoutError(f"{field['name']}: pointer is {field['size']} bytes")
                continue
            base = field["type"]
            if "array" not in field and base not in layout:
                if base not in SCALAR_SIZES:
                    raise LayoutError(
                        f"{field['name']}: unknown base type {base!r} - refusing to guess"
                    )
                if field["size"] != SCALAR_SIZES[base]:
                    raise LayoutError(
                        f"{field['name']}: {base} is {field['size']} bytes, expected "
                        f"{SCALAR_SIZES[base]} on LP64"
                    )
                scalar.setdefault(base, field["size"])

    for name, entry in layout.items():
        for field in entry["fields"]:
            if field.get("pointer"):
                continue
            base = field["type"]
            count = field.get("array", 1)
            if base in layout:
                expected = layout[base]["size"] * count
                kind = f"{base}{f'[{count}]' if count > 1 else ''}"
            elif base in scalar:
                expected = scalar[base] * count
                kind = f"{base}{f'[{count}]' if count > 1 else ''}"
            else:
                raise LayoutError(f"{name}.{field['name']}: unknown base type {base!r}")
            if field["size"] != expected:
                raise LayoutError(
                    f"{name}.{field['name']}: {kind} is {field['size']} bytes, expected {expected}"
                )


def resolve_path(reference: dict, path: str, *, root: str = "bTheme") -> list[dict]:
    """Follow a dotted path like "tui.wcol_regular.outline" through the measured layout.

    Every entry carries the offset from the start of *root* (``absolute_offset``), which is what
    an offset table needs; the per-struct offset is kept alongside it so a reader can see both.
    Pointers are refused: their target is not part of the struct.
    """
    segments = path.split(".")
    current = root
    base = 0
    resolved: list[dict] = []
    for index, segment in enumerate(segments):
        struct = reference["structs"].get(current)
        if struct is None:
            raise LayoutError(f"{'.'.join(segments[:index])}: {current!r} is not a struct")
        field = next((f for f in struct["fields"] if f["name"] == segment), None)
        if field is None:
            raise LayoutError(f"{current} has no member {segment!r}")
        absolute = base + field["offset"]
        resolved.append({**field, "struct": current, "absolute_offset": absolute})
        if index < len(segments) - 1:
            if field.get("pointer"):
                raise LayoutError(f"{'.'.join(segments[: index + 2])}: cannot follow a pointer")
            nested = field["type"].removeprefix("struct ").strip()
            if nested not in reference["structs"]:
                raise LayoutError(f"{segment!r} is not a nested struct")
            current, base = nested, absolute
    return resolved


def load_committed(path: Path = OUTPUT) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def differences(expected: dict, actual: dict) -> list[str]:
    problems: list[str] = []
    if expected["abi"] != actual["abi"]:
        problems.append(f"abi {actual['abi']} != committed {expected['abi']}")
    if expected["header"]["sha256"] != actual["header"]["sha256"]:
        problems.append("the DNA header changed; regenerate the layout reference")
    for name, entry in expected["structs"].items():
        if name not in actual["structs"]:
            problems.append(f"struct {name} disappeared")
            continue
        if entry["size"] != actual["structs"][name]["size"]:
            problems.append(
                f"{name}: size {actual['structs'][name]['size']} != committed {entry['size']}"
            )
        current = {f["name"]: f for f in actual["structs"][name]["fields"]}
        for field in entry["fields"]:
            found = current.get(field["name"])
            if found is None:
                problems.append(f"{name}.{field['name']} disappeared")
            elif found["offset"] != field["offset"] or found["size"] != field["size"]:
                problems.append(
                    f"{name}.{field['name']}: offset/size {found['offset']}/{found['size']} != "
                    f"{field['offset']}/{field['size']}"
                )
    for name in actual["structs"]:
        if name not in expected["structs"]:
            problems.append(f"new struct {name} is not in the reference")
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="verify the committed reference")
    parser.add_argument("--struct", help="print the layout of one struct")
    parser.add_argument("--path", help="print the offset chain of e.g. tui.editor_border")
    parser.add_argument("--cc", help="compiler to use (default: gcc)")
    parser.add_argument("--output", type=Path, default=OUTPUT)
    args = parser.parse_args(argv)

    if args.path:
        reference = load_committed(args.output) if args.output.is_file() else build_reference(cc=args.cc)
        try:
            chain = resolve_path(reference, args.path)
        except LayoutError as error:
            print(f"error: {error}", file=sys.stderr)
            return 2
        for entry in chain:
            print(
                f"  +{entry['absolute_offset']:>6}  {entry['size']:>5}  "
                f"{entry['struct']}.{entry['name']}  ({entry['type']})"
            )
        print(f"  = {args.path} at +{chain[-1]['absolute_offset']}, {chain[-1]['size']} bytes")
        return 0

    if args.struct:
        reference = load_committed(args.output) if args.output.is_file() else build_reference(cc=args.cc)
        entry = reference["structs"].get(args.struct)
        if entry is None:
            print(f"error: no struct {args.struct!r}", file=sys.stderr)
            return 2
        print(f"struct {args.struct}  ({entry['size']} bytes)")
        for field in entry["fields"]:
            print(f"  +{field['offset']:>6}  {field['size']:>5}  {field['name']}")
        return 0

    try:
        reference = build_reference(cc=args.cc)
    except LayoutError as error:
        print(f"error: {error}", file=sys.stderr)
        return 1

    if args.check:
        if not args.output.is_file():
            print(f"error: {args.output} does not exist; run without --check", file=sys.stderr)
            return 1
        problems = differences(load_committed(args.output), reference)
        if problems:
            print("layout reference is out of date:")
            for problem in problems:
                print(f"  - {problem}")
            return 1
        count = len(reference["structs"])
        fields = sum(len(s["fields"]) for s in reference["structs"].values())
        print(
            f"OK: layout matches {reference['header']['file']} "
            f"({count} structs, {fields} fields, {reference['abi']['pointer_size']}-byte pointers)"
        )
        return 0

    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(reference, indent=2) + "\n", encoding="utf-8")
    count = len(reference["structs"])
    fields = sum(len(s["fields"]) for s in reference["structs"].values())
    print(f"wrote {args.output} ({count} structs, {fields} fields)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
