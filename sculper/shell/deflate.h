// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Deflate, from a vendored compressor.
//
// Why there is a component here at all: a PNG is a header, a zlib stream and a CRC. The header and
// the CRC were always ours; the stream was written with *stored* blocks, because a build without a
// compressor cannot compress. That made a 900x600 window 1.6 MB - fine for a file, useless for a
// channel that has to carry the picture through text.
//
// The component is miniz (`vendor/miniz/`, MIT, pinned in its MANIFEST): one small C file per job,
// no build system of its own, and an inflater that ships with the deflater - which is what makes the
// test possible: this file compresses, the test decompresses with the same library's other half, and
// a CI step decompresses again with Python's zlib, an implementation that has never seen miniz.
//
// Two promises:
//
//  * **The bytes are the same on every run.** Level, window and strategy are fixed, and miniz is
//    deterministic for fixed settings - so a PNG written here is a golden file, not a snapshot.
//  * **A stream that is not one is refused as a sentence.** `zlib_decompress` never returns half a
//    picture: either the stream inflates to the very last byte, or the caller gets an error string.

#pragma once

#include <string>
#include <string_view>

namespace sculper::shell {

/// The deflate level used everywhere: 6 is zlib's default, and the measurement in
/// `docs/13-agent-bilder.md` shows what the levels cost (1: 36 KiB, 6: 27 KiB, 9: 24 KiB on a window).
inline constexpr int kDeflateLevel = 6;

/// `bytes` as a zlib stream (RFC 1950: two header bytes, deflate, Adler-32).
bool zlib_compress(std::string_view bytes, std::string* out, std::string* error);

/// The inverse, for tests and for anyone reading a stream back. Refuses a stream that is not zlib,
/// and a stream that ends early.
bool zlib_decompress(std::string_view stream, std::string* out, std::string* error);

}  // namespace sculper::shell
