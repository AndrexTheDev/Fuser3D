# SPDX-FileCopyrightText: 2026 the Sculper contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""Delta updates: send the difference, verify the whole.

A full installer is 80-160 MB. Between two releases of the same series most of those bytes are
identical - the Qt runtime, the Python-free core, the same icons - and every user downloads all of
them again. A delta package carries only the changed byte ranges, and this module is the format, the
encoder and the decoder for it.

Four decisions, in the order they matter:

* **The output is what is verified, never the patch.** A patch is a set of instructions written by a
  server; applying it is only trusted because the *result* has to hash to the digest the signed
  manifest published. A patch that patches the wrong base, or that was tampered with, produces a
  result with the wrong hash and is thrown away - there is no code path that installs an unverified
  result.

* **The format is boring on purpose.** A header with the sizes and the target digest, then a flat
  list of two operations: copy a byte range from the old file, or carry new bytes. No compression, no
  offsets into the patch, no backward references inside the patch. Boring means a decoder that can be
  read in one sitting and a failure that names its own cause.

* **Deterministic.** The same two files produce the same patch, byte for byte, on any machine. A
  release process that produces a different patch every run cannot cache, cannot reproduce and cannot
  be compared across platforms.

* **The limit is named, not hidden.** Patching happens in memory: a 150 MB installer needs roughly
  300 MB of RSS (source plus target) while it is patched. That is fine for an installer and wrong for
  a 4 GB asset pack, and the roadmap says so instead of pretending the module scales.
"""
from __future__ import annotations

import argparse
import hashlib
import struct
import sys
from dataclasses import dataclass
from pathlib import Path

MAGIC = b"SCDL"
FORMAT_VERSION = 1
BLOCK_SIZE = 4096
_HEADER = struct.Struct("<4sH I Q Q 32s I")  # magic, version, block, source, target, digest, ops
_OP_COPY = 0
_OP_ADD = 1
_OP_COPY_TAIL = struct.Struct("<Q I")  # offset, length
_OP_ADD_TAIL = struct.Struct("<I")  # length, then the bytes
_MAX_OPS = 1 << 24
# A rolling hash needs a multiplier and its highest power; both are mod 2**64 and are the only magic
# numbers in the file, which is why they are named here rather than inlined three times.
_ROLL_BASE = 257
_ROLL_MASK = (1 << 64) - 1


class DeltaError(RuntimeError):
    """A patch that cannot be created, or one that must not be applied.

    `reason` is a stable token (`format`, `truncated`, `bounds`, `digest`, `size`, `version`) that the
    CLI and the tests use instead of matching English text.
    """

    def __init__(self, reason: str, message: str) -> None:
        super().__init__(message)
        self.reason = reason


@dataclass(frozen=True)
class DeltaStats:
    """What a created patch contains, for the log and for the tests."""

    source_bytes: int
    target_bytes: int
    patch_bytes: int
    copies: int
    additions: int

    @property
    def ratio(self) -> float:
        """Patch size divided by target size; 1.0 means "nothing was saved"."""
        if self.target_bytes == 0:
            return 0.0
        return self.patch_bytes / self.target_bytes


def _rolling_powers(window: int) -> list[int]:
    powers = [1]
    for _ in range(window - 1):
        powers.append((powers[-1] * _ROLL_BASE) & _ROLL_MASK)
    return powers


def _window_hash(data: bytes, powers: list[int]) -> int:
    total = 0
    for index, byte in enumerate(data):
        total = (total + byte * powers[len(data) - 1 - index]) & _ROLL_MASK
    return total


def _index_source(source: bytes) -> dict[int, list[int]]:
    """Hash every block-aligned window of the source, keeping the offsets for collisions."""
    index: dict[int, list[int]] = {}
    powers = _rolling_powers(BLOCK_SIZE)
    for offset in range(0, len(source) - BLOCK_SIZE + 1, BLOCK_SIZE):
        digest = _window_hash(source[offset : offset + BLOCK_SIZE], powers)
        index.setdefault(digest, []).append(offset)
    return index


def _match_length(source: bytes, source_offset: int, target: bytes, target_offset: int) -> int:
    """How many bytes agree from those two positions - the copy is extended as far as it goes."""
    limit = min(len(source) - source_offset, len(target) - target_offset)
    length = 0
    # Compares in slices: a byte loop over a 100 MB installer is measurable, a memcmp is not.
    step = 4096
    while length < limit:
        chunk = min(step, limit - length)
        if source[source_offset + length : source_offset + length + chunk] != target[
            target_offset + length : target_offset + length + chunk
        ]:
            for index in range(chunk):
                if source[source_offset + length + index] != target[target_offset + length + index]:
                    return length + index
        length += chunk
    return length


def create_delta(source: bytes, target: bytes) -> bytes:
    """Encodes `target` as a patch against `source`. Deterministic for equal inputs."""
    block = BLOCK_SIZE
    index = _index_source(source)
    powers = _rolling_powers(block)
    highest = powers[block - 1]

    operations: list[tuple[int, int, int, bytes]] = []  # (kind, offset_or_0, length, payload)
    pending: int | None = None
    position = 0
    window_hash = _window_hash(target[:block], powers) if len(target) >= block else 0

    while position < len(target):
        matched = 0
        source_offset = 0
        if len(target) - position >= block:
            for candidate in index.get(window_hash, ()):
                if source[candidate : candidate + block] == target[position : position + block]:
                    matched = _match_length(source, candidate, target, position)
                    source_offset = candidate
                    break

        if matched >= block:
            if pending is not None:
                operations.append((_OP_ADD, 0, position - pending, target[pending:position]))
                pending = None
            operations.append((_OP_COPY, source_offset, matched, b""))
            position += matched
            if len(target) - position >= block:
                window_hash = _window_hash(target[position : position + block], powers)
            continue

        if pending is None:
            pending = position
        position += 1
        if len(target) - position >= block:
            # Slide the window by one byte: subtract the byte that leaves, add the one that arrives.
            leaving = target[position - 1]
            arriving = target[position - 1 + block]
            window_hash = (
                (window_hash - leaving * highest) * _ROLL_BASE + arriving
            ) & _ROLL_MASK

    if pending is not None:
        operations.append((_OP_ADD, 0, len(target) - pending, target[pending:]))

    if len(operations) > _MAX_OPS:
        raise DeltaError("ops", f"{len(operations)} operations is more than the format allows")

    body = bytearray()
    for kind, offset, length, payload in operations:
        body.append(kind)
        if kind == _OP_COPY:
            body += _OP_COPY_TAIL.pack(offset, length)
        else:
            body += _OP_ADD_TAIL.pack(length)
            body += payload

    header = _HEADER.pack(
        MAGIC,
        FORMAT_VERSION,
        block,
        len(source),
        len(target),
        hashlib.sha256(target).digest(),
        len(operations),
    )
    return header + bytes(body)


def read_header(delta: bytes) -> tuple[int, int, int, str, int]:
    """(block size, source size, target size, target digest hex, operation count), or a `DeltaError`."""
    if len(delta) < _HEADER.size:
        raise DeltaError("truncated", f"{len(delta)} bytes is shorter than the {_HEADER.size}-byte header")
    magic, version, block, source_size, target_size, digest, ops = _HEADER.unpack_from(delta)
    if magic != MAGIC:
        raise DeltaError("format", f"not a Sculper delta: magic {magic!r}")
    if version != FORMAT_VERSION:
        raise DeltaError("version", f"delta format {version} is not supported (this build reads {FORMAT_VERSION})")
    if block == 0:
        raise DeltaError("format", "a block size of zero cannot be indexed")
    if ops > _MAX_OPS:
        raise DeltaError("format", f"{ops} operations exceeds the format's limit")
    return block, source_size, target_size, digest.hex(), ops


def stats(delta: bytes) -> DeltaStats:
    """Counts the operations without applying them - for the release log."""
    _, source_size, target_size, _, ops = read_header(delta)
    position = _HEADER.size
    copies = 0
    additions = 0
    for _ in range(ops):
        if position >= len(delta):
            raise DeltaError("truncated", "the operation list ends before its count")
        kind = delta[position]
        position += 1
        if kind == _OP_COPY:
            if position + _OP_COPY_TAIL.size > len(delta):
                raise DeltaError("truncated", "a copy operation is cut off")
            _, length = _OP_COPY_TAIL.unpack_from(delta, position)
            position += _OP_COPY_TAIL.size
            copies += 1
        elif kind == _OP_ADD:
            if position + _OP_ADD_TAIL.size > len(delta):
                raise DeltaError("truncated", "an add operation is cut off")
            (length,) = _OP_ADD_TAIL.unpack_from(delta, position)
            position += _OP_ADD_TAIL.size + length
            additions += 1
        else:
            raise DeltaError("format", f"unknown operation {kind} at byte {position - 1}")
        if position > len(delta):
            raise DeltaError("truncated", "the operation list runs past the end of the patch")
    if position != len(delta):
        raise DeltaError("trailing", f"{len(delta) - position} bytes follow the operation list")
    return DeltaStats(
        source_bytes=source_size,
        target_bytes=target_size,
        patch_bytes=len(delta),
        copies=copies,
        additions=additions,
    )


def apply_delta(source: bytes, delta: bytes) -> bytes:
    """Rebuilds the target. Raises `DeltaError` for anything that is not exactly right."""
    block, source_size, target_size, digest, ops = read_header(delta)
    del block  # the decoder does not need it: operations carry their own offsets and lengths
    if len(source) != source_size:
        raise DeltaError(
            "size", f"the patch was made for a {source_size}-byte base, this one is {len(source)}"
        )
    result = bytearray()
    position = _HEADER.size
    for _ in range(ops):
        if position >= len(delta):
            raise DeltaError("truncated", "the operation list ends before its count")
        kind = delta[position]
        position += 1
        if kind == _OP_COPY:
            if position + _OP_COPY_TAIL.size > len(delta):
                raise DeltaError("truncated", "a copy operation is cut off")
            offset, length = _OP_COPY_TAIL.unpack_from(delta, position)
            position += _OP_COPY_TAIL.size
            if offset + length > len(source):
                raise DeltaError(
                    "bounds",
                    f"copy of {length} bytes at {offset} runs past the {len(source)}-byte base",
                )
            result += source[offset : offset + length]
        elif kind == _OP_ADD:
            if position + _OP_ADD_TAIL.size > len(delta):
                raise DeltaError("truncated", "an add operation is cut off")
            (length,) = _OP_ADD_TAIL.unpack_from(delta, position)
            position += _OP_ADD_TAIL.size
            if position + length > len(delta):
                raise DeltaError("truncated", "an add operation claims more bytes than the patch holds")
            result += delta[position : position + length]
            position += length
        else:
            raise DeltaError("format", f"unknown operation {kind} at byte {position - 1}")
        if len(result) > target_size:
            raise DeltaError("size", f"the operations produced more than the announced {target_size} bytes")
    if position != len(delta):
        raise DeltaError("trailing", f"{len(delta) - position} bytes follow the operation list")
    if len(result) != target_size:
        raise DeltaError("size", f"the operations produced {len(result)} bytes, the header says {target_size}")
    actual = hashlib.sha256(result).hexdigest()
    if actual != digest:
        raise DeltaError(
            "digest",
            f"the rebuilt file hashes to {actual[:16]}..., the patch promises {digest[:16]}...",
        )
    return bytes(result)


# ---------------------------------------------------------------------------------------------
# Files
# ---------------------------------------------------------------------------------------------


def create_delta_files(source: Path, target: Path, out: Path) -> DeltaStats:
    patch = create_delta(source.read_bytes(), target.read_bytes())
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(patch)
    return stats(patch)


def apply_delta_files(source: Path, delta_path: Path, out: Path) -> str:
    """Writes the rebuilt file and returns its SHA-256. Nothing is written when the patch is bad."""
    rebuilt = apply_delta(source.read_bytes(), delta_path.read_bytes())
    out.parent.mkdir(parents=True, exist_ok=True)
    partial = out.with_name(out.name + ".part")
    partial.write_bytes(rebuilt)
    partial.replace(out)
    return hashlib.sha256(rebuilt).hexdigest()


# ---------------------------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------------------------

EXIT_OK = 0
EXIT_USAGE = 2
EXIT_FORMAT = 3
EXIT_DIGEST = 4


def _parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="delta.py",
        description="Create and apply Sculper delta packages (the updater's difference format).",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    create = sub.add_parser("create", help="encode a target file against a source file")
    create.add_argument("--source", type=Path, required=True)
    create.add_argument("--target", type=Path, required=True)
    create.add_argument("--out", type=Path, required=True)

    apply = sub.add_parser("apply", help="rebuild the target from a source file and a patch")
    apply.add_argument("--source", type=Path, required=True)
    apply.add_argument("--delta", type=Path, required=True)
    apply.add_argument("--out", type=Path, required=True)
    apply.add_argument("--sha256", default="", help="the digest the rebuilt file must have")

    verify = sub.add_parser("verify", help="check that a patch is well formed and report its stats")
    verify.add_argument("--delta", type=Path, required=True)
    return parser


def main(argv: list[str] | None = None) -> int:
    args = _parser().parse_args(argv)
    try:
        if args.command == "create":
            created = create_delta_files(args.source, args.target, args.out)
            print(
                f"wrote {args.out}: {created.patch_bytes} bytes for a {created.target_bytes}-byte target "
                f"({created.ratio:.1%}), {created.copies} copy and {created.additions} add operation(s)"
            )
            return EXIT_OK
        if args.command == "apply":
            digest = apply_delta_files(args.source, args.delta, args.out)
            if args.sha256 and digest != args.sha256.lower():
                args.out.unlink(missing_ok=True)
                print(f"error: the rebuilt file hashes to {digest}, expected {args.sha256.lower()}")
                return EXIT_DIGEST
            print(f"wrote {args.out}: sha256 {digest}")
            return EXIT_OK
        counted = stats(args.delta.read_bytes())
        print(
            f"{args.delta}: {counted.patch_bytes} bytes, base {counted.source_bytes}, "
            f"target {counted.target_bytes} ({counted.ratio:.1%}), {counted.copies} copy and "
            f"{counted.additions} add operation(s)"
        )
        return EXIT_OK
    except DeltaError as error:
        print(f"error: {error.reason}: {error}")
        return EXIT_FORMAT


if __name__ == "__main__":  # pragma: no cover - the CLI is exercised through main()
    sys.exit(main())
