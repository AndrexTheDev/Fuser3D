#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""SDNA conformance checker for Sculper.

Reads the SDNA ("structure DNA") block from a .blend file -- or a raw SDNA blob --
and computes stable, platform-independent fingerprints of the serialized struct
schema. Sculper uses this to prove that its persistent data layout is identical to
the reference Blender build it forks from.

Two fingerprints are produced:

  structure_hash
      sha256 over *names only*: struct name + ordered (type, field) pairs.
      Independent of compiler, padding, pointer width and endianness.

  layout_hash
      Like structure_hash, but for every field it also encodes either "P" for
      pointer types or "<type>:<byte size>" for value types. This catches the
      dangerous class of changes: reordering, resizing, pointer/inline swaps.

Usage
    sdna_hash.py TARGET.blend                # print fingerprints
    sdna_hash.py TARGET.blend --dump out.json
    sdna_hash.py TARGET.blend --expect ref.json
    sdna_hash.py TARGET.blend --expect ref.json --verbose

TARGET may also be a raw blob that starts with b"SDNA" (handy for unit tests and
for comparing generated DNA without building the whole application).

Reference JSON is produced once per upstream version with --dump and committed to
sdna/ref-<version>.json. `--expect` exits non-zero on any structural or size
difference, so it can be used directly as a CI gate.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
from dataclasses import dataclass, field
from pathlib import Path

SCHEMA_VERSION = 1
BLEND_MAGIC = b"BLENDER"


class SdnaError(Exception):
    """Raised when a file cannot be interpreted as .blend/SDNA data."""


# --------------------------------------------------------------------------- #
# Low-level readers
# --------------------------------------------------------------------------- #

_PREFIX = {"little": "<", "big": ">"}


def _prefix(endian: str) -> str:
    try:
        return _PREFIX[endian]
    except KeyError as exc:  # pragma: no cover - programming error
        raise SdnaError(f"unsupported endianness {endian!r}") from exc


def _align4(offset: int) -> int:
    return (offset + 3) & ~3


def _need(buf: bytes, offset: int, count: int, what: str) -> None:
    if offset < 0 or count < 0 or offset + count > len(buf):
        raise SdnaError(
            f"truncated data while reading {what} "
            f"(need {count} bytes at offset {offset}, buffer is {len(buf)})"
        )


def _tag(buf: bytes, offset: int, expected: bytes) -> int:
    _need(buf, offset, 4, expected.decode("ascii", "replace"))
    found = buf[offset:offset + 4]
    if found != expected:
        raise SdnaError(f"expected tag {expected!r} at offset {offset}, found {found!r}")
    return offset + 4


def _cstring(buf: bytes, offset: int) -> tuple[str, int]:
    end = buf.find(b"\0", offset)
    if end < 0:
        raise SdnaError(f"unterminated string at offset {offset}")
    raw = buf[offset:end]
    try:
        return raw.decode("ascii"), end + 1
    except UnicodeDecodeError as exc:  # pragma: no cover - malformed file
        raise SdnaError(f"non-ascii DNA name at offset {offset}: {raw!r}") from exc


def _u32(buf: bytes, offset: int, endian: str) -> tuple[int, int]:
    _need(buf, offset, 4, "uint32")
    return struct.unpack_from(_prefix(endian) + "I", buf, offset)[0], offset + 4


def _u16(buf: bytes, offset: int, endian: str) -> tuple[int, int]:
    _need(buf, offset, 2, "uint16")
    return struct.unpack_from(_prefix(endian) + "H", buf, offset)[0], offset + 2


# --------------------------------------------------------------------------- #
# SDNA parsing
# --------------------------------------------------------------------------- #

@dataclass
class Field:
    type_index: int
    name_index: int
    type_name: str
    name: str


@dataclass
class Struct:
    name: str
    size: int
    fields: list[Field] = field(default_factory=list)


@dataclass
class Sdna:
    names: list[str]
    types: list[str]
    type_sizes: list[int]
    structs: list[Struct]

    # -- fingerprints ------------------------------------------------------ #

    def structure_hash(self) -> str:
        return hashlib.sha256(self._canonical(layout=False).encode()).hexdigest()

    def layout_hash(self) -> str:
        return hashlib.sha256(self._canonical(layout=True).encode()).hexdigest()

    def _canonical(self, *, layout: bool) -> str:
        lines: list[str] = []
        for st in self.structs:
            parts = []
            for f in st.fields:
                if layout:
                    if self.is_pointer_type(f.type_index):
                        parts.append("P " + f.name)
                    else:
                        parts.append(f"{f.type_name}:{self.type_sizes[f.type_index]} {f.name}")
                else:
                    parts.append(f"{f.type_name} {f.name}")
            lines.append(f"struct {st.name} {{{', '.join(parts)}}}")
        return "\n".join(lines)

    def is_pointer_type(self, type_index: int) -> bool:
        name = self.types[type_index]
        return bool(name) and set(name) == {"*"}

    # -- export ------------------------------------------------------------ #

    def to_json(self, meta: dict) -> dict:
        return {
            "schema": SCHEMA_VERSION,
            "meta": meta,
            "structure_hash": self.structure_hash(),
            "layout_hash": self.layout_hash(),
            "counts": {
                "names": len(self.names),
                "types": len(self.types),
                "structs": len(self.structs),
            },
            "structs": {
                st.name: {
                    "size": st.size,
                    "fields": [f"{f.type_name} {f.name}" for f in st.fields],
                }
                for st in self.structs
            },
        }


def parse_sdna(buf: bytes, *, endian: str = "little") -> Sdna:
    """Parse a raw SDNA blob (must start with b"SDNA")."""
    offset = _tag(buf, 0, b"SDNA")

    offset = _tag(buf, offset, b"NAME")
    name_count, offset = _u32(buf, offset, endian)
    names: list[str] = []
    for _ in range(name_count):
        value, offset = _cstring(buf, offset)
        names.append(value)

    offset = _align4(offset)
    offset = _tag(buf, offset, b"TYPE")
    type_count, offset = _u32(buf, offset, endian)
    types: list[str] = []
    for _ in range(type_count):
        value, offset = _cstring(buf, offset)
        types.append(value)

    offset = _align4(offset)
    offset = _tag(buf, offset, b"TLEN")
    _need(buf, offset, 2 * type_count, "type lengths")
    type_sizes = list(struct.unpack_from(_prefix(endian) + f"{type_count}H", buf, offset))
    offset += 2 * type_count

    offset = _align4(offset)
    offset = _tag(buf, offset, b"STRC")
    struct_count, offset = _u32(buf, offset, endian)

    structs: list[Struct] = []
    for _ in range(struct_count):
        type_index, offset = _u16(buf, offset, endian)
        field_count, offset = _u16(buf, offset, endian)
        if type_index >= len(types):
            raise SdnaError(f"struct type index {type_index} out of range")
        st = Struct(name=types[type_index], size=type_sizes[type_index])
        for _ in range(field_count):
            ftype, offset = _u16(buf, offset, endian)
            fname, offset = _u16(buf, offset, endian)
            if ftype >= len(types) or fname >= len(names):
                raise SdnaError("field index out of range")
            st.fields.append(Field(ftype, fname, types[ftype], names[fname]))
        structs.append(st)

    return Sdna(names=names, types=types, type_sizes=type_sizes, structs=structs)


def read_blend(path: Path) -> tuple[Sdna, dict]:
    """Extract and parse the DNA1 block from a .blend file."""
    buf = path.read_bytes()
    if buf.startswith(b"SDNA"):
        return parse_sdna(buf), {"source": str(path), "kind": "raw-sdna"}

    if not buf.startswith(BLEND_MAGIC):
        raise SdnaError(f"{path} is not a .blend file (missing BLENDER magic)")

    _need(buf, 7, 2, "header")
    pointer_char = buf[7:8]
    endian_char = buf[8:9]
    version_raw = buf[9:12]
    if pointer_char not in (b"_", b"-"):
        raise SdnaError(f"invalid pointer-size marker {pointer_char!r}")
    if endian_char not in (b"v", b"V"):
        raise SdnaError(f"invalid endianness marker {endian_char!r}")

    pointer_size = 4 if pointer_char == b"_" else 8
    endian = "little" if endian_char == b"v" else "big"
    try:
        version = version_raw.decode("ascii")
    except UnicodeDecodeError as exc:
        raise SdnaError(f"invalid version bytes {version_raw!r}") from exc

    offset = 12
    # BHead layout: code[4] | len:int32 | old address:pointer_size | sdna:int32 | count:int32
    header_size = 4 + 4 + pointer_size + 4 + 4
    while True:
        _need(buf, offset, header_size, "file block header")
        code = buf[offset:offset + 4]
        if code == b"ENDB":
            raise SdnaError("reached ENDB without finding a DNA1 block")
        block_len, = struct.unpack_from(_prefix(endian) + "I", buf, offset + 4)
        data_offset = offset + header_size
        _need(buf, data_offset, block_len, f"block {code!r} payload")
        if code == b"DNA1":
            sdna = parse_sdna(buf[data_offset:data_offset + block_len], endian=endian)
            return sdna, {
                "source": str(path),
                "kind": "blend",
                "blend_version": version,
                "endian": endian,
                "pointer_size": pointer_size,
            }
        offset = data_offset + block_len


# --------------------------------------------------------------------------- #
# Comparison
# --------------------------------------------------------------------------- #

def compare(reference: dict, current: dict) -> list[str]:
    """Return a list of human-readable differences (empty means conformant)."""
    problems: list[str] = []

    for key in ("structure_hash", "layout_hash"):
        if reference.get(key) != current.get(key):
            problems.append(f"{key} differs: ref={reference.get(key)} got={current.get(key)}")

    ref_structs: dict = reference.get("structs", {})
    cur_structs: dict = current.get("structs", {})

    missing = sorted(set(ref_structs) - set(cur_structs))
    extra = sorted(set(cur_structs) - set(ref_structs))
    if missing:
        problems.append(f"{len(missing)} struct(s) missing, e.g. {', '.join(missing[:5])}")
    if extra:
        problems.append(f"{len(extra)} unexpected struct(s), e.g. {', '.join(extra[:5])}")

    for name in sorted(set(ref_structs) & set(cur_structs)):
        ref, cur = ref_structs[name], cur_structs[name]
        if ref["size"] != cur["size"]:
            problems.append(
                f"{name}: size {ref['size']} -> {cur['size']} "
                f"({cur['size'] - ref['size']:+d} bytes)"
            )
        if ref["fields"] != cur["fields"]:
            ref_only = [f for f in ref["fields"] if f not in cur["fields"]]
            cur_only = [f for f in cur["fields"] if f not in ref["fields"]]
            if ref_only or cur_only:
                detail = []
                if ref_only:
                    detail.append("removed/changed: " + ", ".join(ref_only[:3]))
                if cur_only:
                    detail.append("added/changed: " + ", ".join(cur_only[:3]))
                problems.append(f"{name}: field(s) differ - " + "; ".join(detail))
            else:
                problems.append(f"{name}: field order differs")

    return problems


# --------------------------------------------------------------------------- #
# CLI
# --------------------------------------------------------------------------- #

def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="sdna_hash",
        description="Fingerprint and compare Blender/Sculper SDNA layouts.",
    )
    parser.add_argument("target", type=Path, help=".blend file or raw SDNA blob")
    parser.add_argument("--dump", type=Path, help="write the fingerprint JSON here")
    parser.add_argument("--expect", type=Path, help="reference JSON to compare against")
    parser.add_argument("--verbose", action="store_true", help="print counts and hashes")
    args = parser.parse_args(argv)

    try:
        sdna, meta = read_blend(args.target)
    except (OSError, SdnaError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    result = sdna.to_json(meta)

    if args.dump:
        args.dump.parent.mkdir(parents=True, exist_ok=True)
        args.dump.write_text(json.dumps(result, indent=2, sort_keys=True) + "\n")
        print(f"wrote {args.dump}")

    if args.verbose or not args.expect:
        print(f"target            : {args.target}")
        print(f"kind              : {meta['kind']}")
        if meta["kind"] == "blend":
            print(f"blend version     : {meta['blend_version']}")
            print(f"endian / pointer  : {meta['endian']} / {meta['pointer_size']} bytes")
        print(f"names/types/structs: {len(sdna.names)}/{len(sdna.types)}/{len(sdna.structs)}")
        print(f"structure_hash    : {result['structure_hash']}")
        print(f"layout_hash       : {result['layout_hash']}")

    if args.expect:
        try:
            reference = json.loads(args.expect.read_text())
        except (OSError, json.JSONDecodeError) as exc:
            print(f"error: cannot read reference {args.expect}: {exc}", file=sys.stderr)
            return 2

        problems = compare(reference, result)
        ref_meta = reference.get("meta", {})
        if ref_meta.get("kind") == "blend" and meta.get("kind") == "blend":
            if ref_meta.get("pointer_size") != meta.get("pointer_size"):
                print(
                    "note: pointer size differs from reference "
                    f"({ref_meta.get('pointer_size')} vs {meta.get('pointer_size')}); "
                    "structure_hash is still comparable, layout_hash is not",
                    file=sys.stderr,
                )

        if problems:
            print(f"\nSDNA CONFORMANCE FAILED - {len(problems)} problem(s):", file=sys.stderr)
            for problem in problems:
                print(f"  - {problem}", file=sys.stderr)
            return 1

        print("SDNA conformance: OK")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
