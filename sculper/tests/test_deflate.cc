// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The compressor behind the PNG writer.
//
// Why a suite of its own: `Surface::write_png` is checked as a *file* (chunks, CRCs, pixels), and a
// file test that speaks of "smaller" is worth nothing unless the stream inside it is really a zlib
// stream. So this suite goes one level down and checks the three things the PNG relies on:
//
//  * **The bytes come back.** A round trip over a megabyte of structured data, byte for byte - and a
//    second one over data that no compressor can help, because a writer that inflates the file for
//    noise is a writer that makes a screenshot bigger than the pixels in it.
//  * **The stream is a zlib stream, not raw deflate.** RFC 1950 puts a CMF/FLG pair in front and an
//    Adler-32 behind; the test recomputes the Adler-32 itself, so "it is zlib" is arithmetic and not
//    a claim about the library.
//  * **It refuses what it cannot read.** Garbage, a truncated stream, two odd bytes: each is an error
//    string, not half a picture. A decompressor that returned what it had would turn a broken file
//    into a plausible one.
//
// Independence from the library is bought elsewhere: `tools/image/png_verify.py` decodes a PNG with
// Python's `zlib` - an implementation that has never seen miniz - and compares the pixels with the
// PPM the same program writes. This suite is about our *use* of the component.

#include "../shell/deflate.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

int failures = 0;
int checks = 0;

void check(bool ok, const char* what, int line) {
  ++checks;
  if (!ok) {
    ++failures;
    std::fprintf(stderr, "  FAIL (line %d): %s\n", line, what);
  }
}

#define CHECK(condition) check((condition), #condition, __LINE__)

/// Adler-32 as RFC 1950 defines it, computed here so the stream's tail is checked by arithmetic and
/// not by asking the compressor whether it agrees with itself.
std::uint32_t adler32_reference(const std::string& bytes) {
  std::uint32_t a = 1;
  std::uint32_t b = 0;
  for (char byte : bytes) {
    a = (a + static_cast<std::uint8_t>(byte)) % 65521u;
    b = (b + a) % 65521u;
  }
  return (b << 16) | a;
}

std::uint32_t be32(const std::string& bytes, std::size_t at) {
  return (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[at])) << 24) |
         (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[at + 1])) << 16) |
         (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[at + 2])) << 8) |
         static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[at + 3]));
}

/// A picture-like payload: rows of a gradient with a hard edge, which is what a frame is - and the
/// thing deflate is good at, so the ratio is a real claim and not a property of a repeated string.
std::string structured(std::size_t bytes) {
  std::string out;
  out.reserve(bytes);
  std::size_t x = 0;
  while (out.size() < bytes) {
    out.push_back(static_cast<char>((x / 3) & 0xFF));
    out.push_back(static_cast<char>(x & 0x07 ? 0x40 : 0xFF));
    out.push_back(static_cast<char>(0x20));
    ++x;
  }
  return out;
}

/// Bytes no compressor can help: a linear congruential generator, so the same test runs everywhere.
std::string noise(std::size_t bytes) {
  std::string out;
  out.reserve(bytes);
  std::uint32_t state = 12345;
  for (std::size_t i = 0; i < bytes; ++i) {
    state = state * 1103515245u + 12345u;
    out.push_back(static_cast<char>((state >> 16) & 0xFF));
  }
  return out;
}

void test_the_bytes_come_back() {
  const std::string raw = structured(1u << 20);  // a megabyte: far past the 32 KiB window
  std::string stream;
  std::string error;
  CHECK(sculper::shell::zlib_compress(raw, &stream, &error));
  CHECK(error.empty());
  CHECK(!stream.empty());
  // A frame compresses; a megabyte of it is a fraction of a megabyte.
  CHECK(stream.size() < raw.size() / 4);
  std::string back;
  CHECK(sculper::shell::zlib_decompress(stream, &back, &error));
  CHECK(error.empty());
  CHECK(back == raw);
}

void test_noise_does_not_blow_up() {
  const std::string raw = noise(200000);
  std::string stream;
  std::string error;
  CHECK(sculper::shell::zlib_compress(raw, &stream, &error));
  // Deflate may choose stored blocks for incompressible input; it must not make the file much
  // bigger, or a screenshot of noise would be larger than the pixels it holds.
  CHECK(stream.size() < raw.size() + 1024);
  std::string back;
  CHECK(sculper::shell::zlib_decompress(stream, &back, &error));
  CHECK(back == raw);
}

void test_the_stream_is_a_zlib_stream() {
  const std::string raw = structured(40000);
  std::string stream;
  std::string error;
  CHECK(sculper::shell::zlib_compress(raw, &stream, &error));
  CHECK(stream.size() > 6);
  if (stream.size() < 6) return;
  // CMF: compression method 8 (deflate), window 15 (CINFO 7). FLG: no dictionary, a check value that
  // makes CMF*256+FLG a multiple of 31.
  const auto cmf = static_cast<std::uint8_t>(stream[0]);
  const auto flg = static_cast<std::uint8_t>(stream[1]);
  CHECK((cmf & 0x0Fu) == 8u);
  CHECK((cmf >> 4) == 7u);
  CHECK((flg & 0x20u) == 0u);  // no preset dictionary
  CHECK(((static_cast<std::uint32_t>(cmf) << 8) | flg) % 31u == 0u);
  // And the Adler-32 at the end is the Adler-32 of the *uncompressed* bytes.
  CHECK(be32(stream, stream.size() - 4) == adler32_reference(raw));
}

void test_the_same_bytes_are_written_twice() {
  const std::string raw = structured(100000);
  std::string first;
  std::string second;
  std::string error;
  CHECK(sculper::shell::zlib_compress(raw, &first, &error));
  CHECK(sculper::shell::zlib_compress(raw, &second, &error));
  CHECK(first == second);
  // pb: a golden file needs the same bytes on every machine, and level, window and strategy are the
  // three numbers that decide it - they are constants in the header, so a change there is a change
  // that has to be argued for.
  CHECK(sculper::shell::kDeflateLevel == 6);
}

void test_a_stream_that_is_not_one_is_refused() {
  std::string out;
  std::string error;

  // Nothing at all, and something too short to carry a header.
  CHECK(!sculper::shell::zlib_decompress("", &out, &error));
  CHECK(!error.empty());
  CHECK(out.empty());
  error.clear();
  CHECK(!sculper::shell::zlib_decompress("x", &out, &error));
  CHECK(!error.empty());

  // Garbage of a plausible length: the header is wrong, so miniz refuses.
  error.clear();
  std::string garbage(64, '\x55');
  CHECK(!sculper::shell::zlib_decompress(garbage, &out, &error));
  CHECK(!error.empty());
  CHECK(out.empty());

  // A real stream with its tail cut off must not come back as "the part that was there".
  const std::string raw = structured(20000);
  std::string stream;
  CHECK(sculper::shell::zlib_compress(raw, &stream, &error));
  CHECK(stream.size() > 20);
  std::string truncated = stream.substr(0, stream.size() - 8);
  error.clear();
  out.clear();
  CHECK(!sculper::shell::zlib_decompress(truncated, &out, &error));
  CHECK(!error.empty());

  // Compressing nothing is a refusal too: a zero-byte stream would be a valid zlib stream and a
  // useless one, and every caller here has bytes to give.
  error.clear();
  std::string compressed;
  CHECK(!sculper::shell::zlib_compress("", &compressed, &error));
  CHECK(!error.empty());
  CHECK(compressed.empty());
}

}  // namespace

int main() {
  std::printf("deflate\n");
  test_the_bytes_come_back();
  test_noise_does_not_blow_up();
  test_the_stream_is_a_zlib_stream();
  test_the_same_bytes_are_written_twice();
  test_a_stream_that_is_not_one_is_refused();
  if (failures == 0) {
    std::printf("  %d checks, 0 failure(s)\n", checks);
    return 0;
  }
  std::printf("  %d checks, %d failure(s)\n", checks, failures);
  return 1;
}
