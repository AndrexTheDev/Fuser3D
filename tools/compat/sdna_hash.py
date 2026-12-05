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

Container formats: both are supported. Blender wrote a 12-byte header with
BHead4/SmallBHead8 up to 4.x ("BLENDER-v502"); since 5.0 it writes a 17-byte header
with LargeBHead8 and 64-bit lengths by default ("BLENDER17-01v0500"), and that is
what the pinned v5.2.5 produces. A reader that only knew the first form would
reject every file from the version this project tracks, so both are parsed here and
tested against fixtures built from Blender's own field layouts
(scripts/modules/_blendfile_header.py: BHead4 = 20 B, SmallBHead8 = 24 B,
LargeBHead8 = 32 B).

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


@dataclass(frozen=True)
class BlendHeader:
    """The first 12 or 17 bytes of a .blend file.

    Blender 5.0 introduced a second container format and writes it by default, so a reader that
    only knows the historic header cannot open a file from the version this project pins. Both
    are handled here; the differences are in the header and in the block header, not in the SDNA
    payload itself.
    """

    format_version: int      # 0 = historic (BLENDER-v280), 1 = current (BLENDER17-01v0500)
    pointer_size: int
    endian: str
    version: str             # the Blender version digits, e.g. "0500" or "280"
    size: int                # header length in bytes

    @property
    def block_header(self) -> struct.Struct:
        prefix = _prefix(self.endian)
        if self.format_version == 1:
            # LargeBHead8: int code, int SDNAnr, uint64 old, int64 len, int64 nr
            return struct.Struct(prefix + "4siQqq")
        if self.pointer_size == 4:
            # BHead4: int code, int len, uint32 old, int SDNAnr, int nr
            return struct.Struct(prefix + "4siIii")
        # SmallBHead8: int code, int len, uint64 old, int SDNAnr, int nr
        return struct.Struct(prefix + "4siQii")

    @property
    def block_header_fields(self) -> tuple[str, ...]:
        return ("code", "sdna_nr", "old", "len", "nr") if self.format_version == 1 else (
            "code",
            "len",
            "old",
            "sdna_nr",
            "nr",
        )


def parse_blend_header(buf: bytes) -> BlendHeader:
    if not buf.startswith(BLEND_MAGIC):
        raise SdnaError("not a .blend file (missing BLENDER magic)")
    _need(buf, 7, 1, "header")

    marker = buf[7:8]
    if marker in (b"_", b"-"):
        # Historic header: 12 bytes, pointer marker, endianness marker, three version digits.
        _need(buf, 8, 4, "header")
        pointer_size = 4 if marker == b"_" else 8
        endian_char = buf[8:9]
        if endian_char not in (b"v", b"V"):
            raise SdnaError(f"invalid endianness marker {endian_char!r}")
        try:
            version = buf[9:12].decode("ascii")
        except UnicodeDecodeError as exc:
            raise SdnaError(f"invalid version bytes {buf[9:12]!r}") from exc
        return BlendHeader(
            format_version=0,
            pointer_size=pointer_size,
            endian="little" if endian_char == b"v" else "big",
            version=version,
            size=12,
        )

    # Current header: BLENDER + 2-digit header size + '-' + 2-digit format + 'v' + 4 digits.
    _need(buf, 7, 10, "header")
    try:
        header_size = int(buf[7:9])
    except ValueError as exc:
        raise SdnaError(f"invalid header size marker {buf[7:9]!r}") from exc
    if header_size != 17:
        raise SdnaError(f"unknown .blend header size {header_size}; only 17 is defined")
    if buf[9:10] != b"-":
        raise SdnaError(f"invalid .blend header separator {buf[9:10]!r}")
    try:
        format_version = int(buf[10:12])
    except ValueError as exc:
        raise SdnaError(f"invalid file format version {buf[10:12]!r}") from exc
    if format_version != 1:
        raise SdnaError(
            f"unsupported .blend file format version {format_version}; this reader knows 0 and 1"
        )
    if buf[12:13] != b"v":
        raise SdnaError(f"invalid endianness marker {buf[12:13]!r} in v1 header")
    try:
        version = buf[13:17].decode("ascii")
    except UnicodeDecodeError as exc:
        raise SdnaError(f"invalid version bytes {buf[13:17]!r}") from exc
    # The version-1 header carries no pointer or endianness marker: it is little-endian and
    # 64-bit by definition.
    return BlendHeader(
        format_version=1, pointer_size=8, endian="little", version=version, size=header_size
    )


def iter_blocks(buf: bytes, header: BlendHeader):
    """Yield (code, payload_offset, length) for the blocks after the header."""
    layout = header.block_header
    offset = header.size
    while offset < len(buf):
        if offset + layout.size > len(buf):
            # Historic writers could truncate the final ENDB block to code+len (8 bytes).
            if buf[offset:offset + 4] == b"ENDB":
                return
            _need(buf, offset, layout.size, "file block header")
        values = dict(zip(header.block_header_fields, layout.unpack_from(buf, offset),
                         strict=True))
        code = values["code"].partition(b"\0")[0]
        if code == b"ENDB":
            return
        length = values["len"]
        if length < 0:
            raise SdnaError(f"block {code!r} claims a negative length {length}")
        data_offset = offset + layout.size
        _need(buf, data_offset, length, f"block {code!r} payload")
        yield code, data_offset, length
        offset = data_offset + length


ZSTD_MAGIC = b"\x28\xb5\x2f\xfd"


def decompress_zstd(buf: bytes) -> bytes:
    """Unwrap a zstd-compressed .blend.

    Since 3.x, "Compress" in Blender writes the whole file as a zstd frame instead of the bare
    header, and the default in the pinned 5.2.5 is compressed. A reader that only knew the plain
    form would reject the ordinary save of the version this project tracks - which is exactly the
    kind of gap the reference file exposed the moment it existed.
    """
    try:
        import zstandard  # type: ignore[import-not-found]
    except ImportError as error:
        raise SdnaError(
            "this .blend is zstd-compressed and the 'zstandard' module is missing; "
            "install it (pinned in tools/toolchain/requirements.txt) or save without compression"
        ) from error
    # Blender writes several concatenated frames (roughly one per 128 KiB) so it can seek while
    # loading; a single-frame decompressor returns only the first one and the file looks truncated.
    decompressor = zstandard.ZstdDecompressor()
    out = bytearray()
    remaining = buf
    try:
        while remaining:
            frame = decompressor.decompressobj()
            out += frame.decompress(remaining)
            if not frame.eof:
                raise SdnaError("zstd frame ends before its frame header promised")
            remaining = frame.unused_data
    except zstandard.ZstdError as error:
        raise SdnaError(f"zstd frame is corrupt: {error}") from error
    if not out:
        raise SdnaError("zstd stream decompressed to zero bytes")
    return bytes(out)


def read_blend(path: Path) -> tuple[Sdna, dict]:
    """Extract and parse the DNA1 block from a .blend file (any container or compression)."""
    buf = path.read_bytes()
    if buf.startswith(b"SDNA"):
        return parse_sdna(buf), {"source": str(path), "kind": "raw-sdna"}

    compression = None
    if buf.startswith(ZSTD_MAGIC):
        buf = decompress_zstd(buf)
        compression = "zstd"
        if not buf.startswith(BLEND_MAGIC):
            raise SdnaError("zstd frame decompressed to something that is not a .blend file")

    header = parse_blend_header(buf)
    for code, data_offset, length in iter_blocks(buf, header):
        if code == b"DNA1":
            sdna = parse_sdna(buf[data_offset:data_offset + length], endian=header.endian)
            return sdna, {
                "source": str(path),
                "kind": "blend",
                "blend_version": header.version,
                "file_format_version": header.format_version,
                "endian": header.endian,
                "pointer_size": header.pointer_size,
                **( {"compression": compression} if compression else {} ),
            }
    raise SdnaError("no DNA1 block found before the end of the file")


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
            print(
                f"blend version     : {meta['blend_version']} "
                f"(container format {meta.get('file_format_version', 0)})"
            )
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
