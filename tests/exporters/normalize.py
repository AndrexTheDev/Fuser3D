#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Canonical forms for export formats: everything that is not the export.

Dokument 06 §6 asks for byte-identical exports "bis auf Zeitstempel, Generator-Strings,
Reihenfolge nichtdeterministischer Maps — alles dokumentiert und normalisiert". This module
is that sentence, executable.

The rule each canonicaliser follows:

  * remove exactly what is *allowed* to differ - a timestamp, a version string, an absolute
    path, a dictionary order - and nothing else;
  * write down what was removed, so a golden file can say "one generator string was
    replaced" instead of "the hash is different";
  * never reorder geometry, faces, accessors or chunks. An export that changes the order of
    its triangles has changed its output, even if a renderer would not notice.

Every function takes and returns *bytes*: a comparison that starts by decoding into a data
structure has already forgiven differences in encoding, and encoding is part of the format.
"""

from __future__ import annotations

import json
import re
import struct
from dataclasses import dataclass, field

#: Floats are compared at six significant digits. Not because float noise is acceptable in
#: an export, but because `0.10000000149011612` and `0.1` are the same number written by two
#: different printf implementations, and a golden file that fails on that is a golden file
#: people disable.
FLOAT_DIGITS = 6

#: Strings that name the program and its version. They are allowed to differ between two
#: builds of the same project, so they are canonicalised - the golden file is about geometry
#: and structure, not about who wrote the bytes.
GENERATOR_RE = re.compile(r"(?i)(blender[^\"',;]*|khronos gltf blender i/o[^\"',;]*)")

OBJ_NUMERIC = re.compile(r"^-?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?$")
PLY_COMMENT = re.compile(r"^comment\s|^obj_info\s")
STL_ASCII_HEADER = re.compile(r"^solid\s")


@dataclass
class Canonical:
    """Canonical bytes plus the list of what had to be canonicalised."""

    files: dict[str, bytes] = field(default_factory=dict)
    notes: list[str] = field(default_factory=list)
    counts: dict[str, int] = field(default_factory=dict)

    def note(self, text: str) -> None:
        if text not in self.notes:
            self.notes.append(text)

    def count(self, name: str, value: int) -> None:
        self.counts[name] = value


def canon_float(text: str) -> str:
    """`0.100000` -> `0.1`, `-0` -> `0`, `1e-07` -> `1e-07` (stable, printf-independent)."""
    try:
        value = float(text)
    except ValueError:
        return text
    if value == 0:
        return "0"
    return f"{value:.{FLOAT_DIGITS}g}"


def canon_token(token: str) -> str:
    return canon_float(token) if OBJ_NUMERIC.match(token) else token


# --------------------------------------------------------------------------- OBJ


def canonical_obj(data: bytes) -> Canonical:
    """Text format: comments (Blender writes its version into one), CRLF, float spelling.

    Face lines are kept token for token - including `1//1` versus `1/1/1`, which some
    importers treat differently. Only the *spelling* of numbers is normalised.
    """
    result = Canonical()
    text = data.decode("utf-8", "replace")
    if "\r\n" in text:
        result.note("CRLF line endings folded to LF")
    lines = text.replace("\r\n", "\n").replace("\r", "\n").split("\n")
    out: list[str] = []
    for line in lines:
        stripped = line.rstrip()
        if not stripped:
            continue
        if stripped.startswith("#"):
            result.note("comment lines removed")
            continue
        parts = stripped.split()
        keyword = parts[0]
        if keyword in ("v", "vn", "vt", "vp"):
            parts = [keyword] + [canon_token(token) for token in parts[1:]]
            result.note("vertex coordinates at 6 significant digits")
        elif keyword == "f":
            # `f` may carry indices *and* material/smoothing groups per token; indices are
            # integers and must survive exactly (`12/3/4`).
            parts = [keyword] + parts[1:]
        if keyword in ("v",):
            result.count("vertices", result.counts.get("vertices", 0) + 1)
        elif keyword in ("vt",):
            result.count("uv", result.counts.get("uv", 0) + 1)
        elif keyword in ("vn",):
            result.count("normals", result.counts.get("normals", 0) + 1)
        elif keyword == "f":
            result.count("faces", result.counts.get("faces", 0) + 1)
        elif keyword in ("usemtl", "o", "g", "s"):
            result.note(f"'{keyword}' statements kept verbatim")
        out.append(" ".join(parts))
    result.files["scene.obj"] = ("\n".join(out) + "\n").encode("utf-8")
    return result


# --------------------------------------------------------------------------- STL


def canonical_stl(data: bytes) -> Canonical:
    """Binary STL: the 80-byte header is free text and holds the exporter's name and version.

    Nothing else in the file is allowed to differ - triangles are fixed 50-byte records, and
    a changed byte there is a changed tessellation.
    """
    result = Canonical()
    if len(data) < 84:
        raise ValueError(f"binary STL is at least 84 bytes, got {len(data)}")
    triangles = struct.unpack("<I", data[80:84])[0]
    expected = 84 + triangles * 50
    if len(data) != expected:
        raise ValueError(f"STL declares {triangles} triangles ({expected} bytes), file is "
                         f"{len(data)} bytes")
    header = data[:80]
    if any(header):
        result.note("80-byte header zeroed (exporter name and version live there)")
    else:
        # Blender 5.2 writes an all-zero header. Saying so is not noise: the absence of a note
        # would read as "this canonicaliser forgot about the header".
        result.note("header already zero")
    body = data[84:]
    # A canonical header keeps the triangle count legible in a hex dump without carrying
    # anything that changes between runs.
    result.files["scene.stl"] = header_zero() + struct.pack("<I", triangles) + body
    result.count("triangles", triangles)
    return result


def header_zero() -> bytes:
    return b"\0" * 80


def canonical_stl_ascii(data: bytes) -> Canonical:
    """ASCII STL: `solid <name>` where the name is free text, and printf-written floats."""
    result = Canonical()
    text = data.decode("utf-8", "replace")
    lines: list[str] = []
    for line in text.replace("\r\n", "\n").split("\n"):
        stripped = line.strip()
        if not stripped:
            continue
        if STL_ASCII_HEADER.match(stripped):
            if stripped != "solid":
                result.note("solid name replaced")
            lines.append("solid")
            continue
        parts = [canon_token(token) if token not in ("vertex", "facet", "normal", "endfacet",
                                                     "outer", "loop", "endloop", "endsolid")
                 else token for token in stripped.split()]
        lines.append(" ".join(parts))
    result.files["scene.stl"] = b"\n".join(line.encode("utf-8") for line in lines) + b"\n"
    result.count("triangles", sum(1 for line in lines if line.startswith("facet")))
    return result


# --------------------------------------------------------------------------- PLY


def canonical_ply(data: bytes) -> Canonical:
    """PLY: the header is text and carries `comment`/`obj_info` lines; the body stays as is.

    The body is binary in Blender's default and *is* the geometry; it is not touched, so a
    difference there is a real difference. For ASCII PLY the numerals are canonicalised.
    """
    result = Canonical()
    marker = b"end_header\n"
    index = data.find(marker)
    if index < 0:
        raise ValueError("PLY has no end_header")
    header = data[: index + len(marker)]
    body = data[index + len(marker):]
    lines = []
    ascii_body = False
    for line in header.decode("utf-8", "replace").replace("\r\n", "\n").split("\n"):
        stripped = line.strip()
        if not stripped:
            continue
        if PLY_COMMENT.match(stripped):
            result.note("comment/obj_info lines removed")
            continue
        if stripped.startswith("format ascii"):
            ascii_body = True
        lines.append(stripped)
    header_out = ("\n".join(lines) + "\nend_header\n").encode("utf-8")
    if ascii_body:
        body_out = "\n".join(
            " ".join(canon_token(token) for token in line.split())
            for line in body.decode("utf-8", "replace").replace("\r\n", "\n").split("\n")
            if line.strip())
        result.files["scene.ply"] = header_out + body_out.encode("utf-8") + b"\n"
        result.note("ASCII body floats at 6 significant digits")
    else:
        result.files["scene.ply"] = header_out + body
        result.note("binary body preserved byte for byte")
    for line in lines:
        if line.startswith("element vertex"):
            result.count("vertices", int(line.split()[-1]))
        elif line.startswith("element face"):
            result.count("faces", int(line.split()[-1]))
    return result


# --------------------------------------------------------------------------- glTF


def canon_json(value):
    """Recursively round floats and drop values that are not part of the contract."""
    if isinstance(value, float):
        return round(value, FLOAT_DIGITS)
    if isinstance(value, list):
        return [canon_json(item) for item in value]
    if isinstance(value, dict):
        return {key: canon_json(item) for key, item in value.items()}
    return value


def canonical_gltf(document: dict, binary: bytes | None) -> Canonical:
    """glTF is a JSON document; the interesting differences live in four places.

      asset.generator   "Khronos glTF Blender I/O v4.5.40" - differs per exporter build
      buffer/image uri  file names, and absolute paths if the exporter ever writes them
      float spelling    accessor min/max and node transforms
      key order         irrelevant to the format, so it must not decide the hash
    """
    result = Canonical()
    document = json.loads(json.dumps(document))
    asset = document.get("asset")
    if isinstance(asset, dict) and "generator" in asset:
        asset["generator"] = "<generator>"
        result.note("asset.generator replaced")
    for key in ("copyright",):
        if asset and key in asset:
            asset.pop(key)
            result.note(f"asset.{key} dropped")

    for index, buffer in enumerate(document.get("buffers", [])):
        uri = buffer.get("uri")
        if isinstance(uri, str):
            name = f"buffer{index}.bin"
            if uri.split("/")[-1] != name:
                result.note("buffer uri replaced by its index")
            buffer["uri"] = name
    for image in document.get("images", []):
        uri = image.get("uri")
        if isinstance(uri, str):
            image["uri"] = uri.split("/")[-1]
            result.note("image uri reduced to its file name")

    document = canon_json(document)
    text = json.dumps(document, sort_keys=True, indent=1, ensure_ascii=False) + "\n"
    result.files["scene.gltf"] = text.encode("utf-8")
    if binary is not None:
        result.files["buffer0.bin"] = binary
        result.count("buffer_bytes", len(binary))
    result.count("meshes", len(document.get("meshes", [])))
    result.count("nodes", len(document.get("nodes", [])))
    result.count("accessors", len(document.get("accessors", [])))
    result.note("JSON keys sorted, floats at 6 decimals")
    return result


GLB_MAGIC = 0x46546C67
CHUNK_JSON = 0x4E4F534A
CHUNK_BIN = 0x004E4942


def split_glb(data: bytes) -> tuple[dict, bytes | None, dict[str, int]]:
    magic, version, length = struct.unpack("<III", data[:12])
    if magic != GLB_MAGIC:
        raise ValueError("not a GLB container")
    if version != 2:
        raise ValueError(f"GLB version {version}, expected 2")
    if length != len(data):
        raise ValueError(f"GLB declares {length} bytes, file is {len(data)}")
    offset = 12
    document: dict | None = None
    binary: bytes | None = None
    chunks: dict[str, int] = {}
    while offset < len(data):
        chunk_length, chunk_type = struct.unpack("<II", data[offset: offset + 8])
        payload = data[offset + 8: offset + 8 + chunk_length]
        if chunk_type == CHUNK_JSON:
            document = json.loads(payload.decode("utf-8"))
            chunks["json"] = chunk_length
        elif chunk_type == CHUNK_BIN:
            binary = payload
            chunks["bin"] = chunk_length
        else:
            raise ValueError(f"unknown GLB chunk type {chunk_type:#x}")
        offset += 8 + chunk_length
    if document is None:
        raise ValueError("GLB without a JSON chunk")
    return document, binary, chunks


def canonical_glb(data: bytes) -> Canonical:
    """A GLB is the same JSON plus a binary chunk, and the padding is part of the container."""
    result = Canonical()
    document, binary, chunks = split_glb(data)
    inner = canonical_gltf(document, None)
    for note in inner.notes:
        result.note(note)
    text = inner.files["scene.gltf"]
    text += b" " * ((4 - len(text) % 4) % 4)
    body = b""
    if binary is not None:
        body = binary + b"\0" * ((4 - len(binary) % 4) % 4)
    total = 12 + 8 + len(text) + (8 + len(body) if body else 0)
    out = bytearray(struct.pack("<III", GLB_MAGIC, 2, total))
    out += struct.pack("<II", len(text), CHUNK_JSON) + text
    if body:
        out += struct.pack("<II", len(body), CHUNK_BIN) + body
    result.files["scene.glb"] = bytes(out)
    result.count("json_chunk", chunks["json"])
    if binary is not None:
        result.count("buffer_bytes", len(binary))
    return result


# --------------------------------------------------------------------------- dispatch

FORMATS = ("obj", "stl", "ply", "gltf", "glb")


def canonical(fmt: str, payload: dict[str, bytes]) -> Canonical:
    """Canonicalise one export. `payload` maps the written file names to their bytes."""
    if fmt == "obj":
        return canonical_obj(_only(payload))
    if fmt == "stl":
        (data,) = payload.values()
        return canonical_stl(data) if len(data) >= 84 and not data.startswith(b"solid") \
            else canonical_stl_ascii(data)
    if fmt == "ply":
        return canonical_ply(_only(payload))
    if fmt == "gltf":
        binary = next((value for key, value in payload.items() if key.endswith(".bin")), None)
        return canonical_gltf(json.loads(_only(payload).decode("utf-8")), binary)
    if fmt == "glb":
        return canonical_glb(_only(payload))
    raise ValueError(f"unknown format {fmt!r}")


def _only(payload: dict[str, bytes]) -> bytes:
    """The single main file of a payload (everything that is not a .bin sidecar)."""
    for name, data in payload.items():
        if not name.endswith(".bin"):
            return data
    raise ValueError("payload has no main file")
