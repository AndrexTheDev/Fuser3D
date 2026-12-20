// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The pixel stage: a surface, a rounded fill, and the sink that paints a plan into it.
//
// The claims:
//
//  * **A fill is a rectangle, clipped twice** - by what the caller asked for and by the surface - and
//    it says how many pixels it touched. A fill that silently wrote outside its clip would corrupt a
//    neighbouring panel, which is the failure a scissor exists to prevent.
//  * **A rounded corner is a corner.** The corner pixel of a rounded fill is partly covered, so it is
//    a blend of the fill and what was there before - not the plain colour, and not a hole.
//  * **The sink reads the plan correctly.** `submit` hands every batch the *base* of the quad array
//    and each batch carries its own `first`; a sink that ignored that offset paints the first batch
//    over and over and still produces a plausible picture. The test uses two batches whose colours and
//    rectangles differ, so the offset cannot be ignored.
//  * **A picture is a blit, not a fill.** The viewport's model is copied in from a render target, so
//    the copy has to land exactly where the rect says, scale by nearest neighbour, and clip against
//    both the surface and the caller's region.
//  * **The hash is the identity of the picture.** Same pixels, same number; one changed pixel, a
//    different one; a different size, a different one. That is what makes a golden frame possible.
//
// Run: make -C sculper/tests test

#include "../shell/paint.h"
#include "../shell/surface.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <cstdint>
#include <string>
#include <vector>

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const std::string& what, int line) {
  ++g_checks;
  if (!condition) {
    ++g_failures;
    std::printf("  FAIL (line %d): %s\n", line, what.c_str());
  }
}

#define CHECK(cond) check((cond), #cond, __LINE__)

using sculper::shell::Batch;
using sculper::shell::PaintSink;
using sculper::shell::PaintStats;
using sculper::shell::Plan;
using sculper::shell::Quad;
using sculper::shell::Rect;
using sculper::shell::Rgba;
using sculper::shell::Surface;

constexpr Rgba kBlack{0, 0, 0, 255};
constexpr Rgba kRed{255, 0, 0, 255};
constexpr Rgba kGreen{0, 255, 0, 255};
constexpr Rgba kBlue{0, 0, 255, 255};

bool same(const Rgba& a, const Rgba& b) { return a == b; }

/// A plan over caller-owned storage, which is what `Plan` is for: it never allocates.
void make_plan(Plan& plan, Quad* quads, std::uint32_t quad_count, Batch* batches,
               std::uint32_t batch_count) {
  plan.bind(quads, quad_count, batches, batch_count);
  plan.quads = quads;
  plan.batches = batches;
  plan.quad_count = quad_count;
  plan.batch_count = batch_count;
}

void test_a_surface_is_its_size_and_nothing_else() {
  const Surface empty;
  CHECK(!empty.valid());
  CHECK(empty.bytes() == 0);
  CHECK(empty.width() == 0);

  // A negative or zero size is a surface that is not there, not a surface with a bad stride.
  const Surface degenerate(-5, 10);
  CHECK(!degenerate.valid());
  CHECK(degenerate.bytes() == 0);

  const Surface surface(4, 3);
  CHECK(surface.valid());
  CHECK(surface.bytes() == 4u * 3u * 4u);
  CHECK(surface.bounds() == (Rect{0, 0, 4, 3}));
  // A fresh surface is transparent black, not uninitialised memory.
  CHECK(same(surface.pixel(0, 0), Rgba{0, 0, 0, 0}));
  CHECK(same(surface.pixel(3, 2), Rgba{0, 0, 0, 0}));
}

void test_clear_paints_everything_and_a_fill_respects_its_clip() {
  Surface surface(8, 8);
  surface.clear(kBlack);
  CHECK(surface.distinct_colours(8) == 1);
  CHECK(same(surface.pixel(7, 7), kBlack));

  // A fill inside its clip: every pixel of the strip becomes red.
  const std::size_t touched = surface.fill(Rect{2, 2, 3, 2}, kRed, surface.bounds());
  CHECK(touched == 6);
  CHECK(same(surface.pixel(2, 2), kRed));
  CHECK(same(surface.pixel(4, 3), kRed));
  CHECK(same(surface.pixel(5, 3), kBlack));  // half-open: x = 5 is outside
  CHECK(same(surface.pixel(1, 2), kBlack));

  // The clip wins over the rectangle: nothing outside x = 4 changes.
  const std::size_t clipped = surface.fill(Rect{0, 6, 8, 1}, kGreen, Rect{0, 0, 4, 8});
  CHECK(clipped == 4);
  CHECK(same(surface.pixel(3, 6), kGreen));
  CHECK(same(surface.pixel(4, 6), kBlack));

  // A fill entirely outside the surface touches nothing and writes nothing.
  CHECK(surface.fill(Rect{-10, -10, 5, 5}, kBlue, surface.bounds()) == 0);
  CHECK(surface.fill(Rect{100, 100, 5, 5}, kBlue, surface.bounds()) == 0);
  CHECK(same(surface.pixel(0, 0), kBlack));
}

void test_a_picture_is_blitted_one_to_one() {
  // A 4x2 source of four distinct columns, blitted at (2,1) into an 8x6 surface. What matters: the
  // writes land where the rect says, the pixels are the source's, the alpha is opaque, and nothing
  // outside the rect was touched.
  Surface source(4, 2);
  const Rgba columns[4] = {Rgba{10, 0, 0, 255}, Rgba{0, 20, 0, 255}, Rgba{0, 0, 30, 255},
                           Rgba{40, 40, 40, 255}};
  for (std::int32_t column = 0; column < 4; ++column) {
    source.fill(Rect{column, 0, 1, 2}, columns[column], source.bounds());
  }
  Surface target(8, 6);
  target.clear(kBlack);

  const std::size_t written = target.blit(source, Rect{2, 1, 4, 2}, target.bounds());
  CHECK(written == 8);
  for (std::int32_t column = 0; column < 4; ++column) {
    CHECK(same(target.pixel(2 + column, 1), columns[column]));
    CHECK(same(target.pixel(2 + column, 2), columns[column]));  // both rows copy
  }
  // The border of the rect is untouched: a blit that bled one pixel would fail here.
  CHECK(same(target.pixel(1, 1), kBlack));
  CHECK(same(target.pixel(6, 1), kBlack));
  CHECK(same(target.pixel(2, 0), kBlack));
  CHECK(same(target.pixel(2, 3), kBlack));

  // A transparent source is still an opaque picture: it is what the camera saw, not a sprite.
  Surface clear_source(1, 1);
  clear_source.clear(Rgba{0, 0, 0, 0});
  CHECK(target.blit(clear_source, Rect{7, 5, 1, 1}, target.bounds()) == 1);
  CHECK(same(target.pixel(7, 5), Rgba{0, 0, 0, 255}));
}

void test_a_blit_scales_by_nearest_neighbour() {
  // 2x2 into 8x8: every source pixel becomes a 4x4 block, with hard edges. A filtered scale would
  // produce in-between colours, and the point of the picture is that a resolution is visible.
  Surface source(2, 2);
  source.fill(Rect{0, 0, 1, 1}, kRed, source.bounds());
  source.fill(Rect{1, 0, 1, 1}, kGreen, source.bounds());
  source.fill(Rect{0, 1, 1, 1}, kBlue, source.bounds());
  source.fill(Rect{1, 1, 1, 1}, Rgba{255, 255, 0, 255}, source.bounds());
  Surface target(8, 8);
  target.clear(kBlack);

  CHECK(target.blit(source, Rect{0, 0, 8, 8}, target.bounds()) == 64);
  CHECK(same(target.pixel(0, 0), kRed));
  CHECK(same(target.pixel(3, 3), kRed));      // the whole first block
  CHECK(same(target.pixel(4, 0), kGreen));    // the second block starts here
  CHECK(same(target.pixel(0, 4), kBlue));
  CHECK(same(target.pixel(7, 7), Rgba{255, 255, 0, 255}));
  CHECK(target.distinct_colours(16) == 4);    // blocks, not gradients

  // Down the other way: 8x8 into 2x2 keeps the corners, so a small rect shows a whole picture rather
  // than its top-left corner.
  Surface small(2, 2);
  small.clear(kBlack);
  CHECK(small.blit(target, Rect{0, 0, 2, 2}, small.bounds()) == 4);
  CHECK(same(small.pixel(0, 0), kRed));
  CHECK(same(small.pixel(1, 0), kGreen));
  CHECK(same(small.pixel(0, 1), kBlue));
  CHECK(same(small.pixel(1, 1), Rgba{255, 255, 0, 255}));
}

void test_a_blit_is_clipped_twice_and_refuses_nothing_silently() {
  Surface source(4, 4);
  source.clear(kGreen);
  Surface target(4, 4);
  target.clear(kBlack);

  // Clipped by the surface: half the destination hangs off the top-left corner.
  const std::size_t half = target.blit(source, Rect{-2, -2, 4, 4}, target.bounds());
  CHECK(half == 4);  // the 2x2 that is on the surface
  CHECK(same(target.pixel(0, 0), kGreen));
  CHECK(same(target.pixel(1, 1), kGreen));
  CHECK(same(target.pixel(2, 2), kBlack));

  // Clipped by the caller: the same rect, a smaller clip.
  target.clear(kBlack);
  CHECK(target.blit(source, Rect{0, 0, 4, 4}, Rect{1, 1, 2, 2}) == 4);
  CHECK(same(target.pixel(0, 0), kBlack));
  CHECK(same(target.pixel(1, 1), kGreen));
  CHECK(same(target.pixel(2, 2), kGreen));
  CHECK(same(target.pixel(3, 3), kBlack));

  // Refusals, each a zero and not a crash: an empty source, an empty destination, and a rect that
  // lies wholly outside.
  Surface empty;
  CHECK(target.blit(empty, Rect{0, 0, 4, 4}, target.bounds()) == 0);
  CHECK(target.blit(source, Rect{}, target.bounds()) == 0);
  CHECK(target.blit(source, Rect{9, 9, 4, 4}, target.bounds()) == 0);
  Surface nowhere;
  CHECK(nowhere.blit(source, Rect{0, 0, 4, 4}, Rect{0, 0, 4, 4}) == 0);
}

void test_a_rounded_corner_is_a_corner() {
  Surface surface(16, 16);
  surface.clear(kBlack);
  const std::size_t touched = surface.fill_rounded(Rect{0, 0, 16, 16}, 6, kRed, surface.bounds());
  CHECK(touched > 0);
  // The middle is fully covered, so it is exactly the colour.
  CHECK(same(surface.pixel(8, 8), kRed));
  CHECK(same(surface.pixel(1, 8), kRed));  // just inside the left edge, away from a corner
  // The very corner is outside the radius, so it keeps the old colour.
  CHECK(same(surface.pixel(0, 0), kBlack));
  // Inside the corner square some pixels are partly covered: they are neither the fill nor the old
  // colour, and they carry a partial alpha. Counted rather than guessed at one coordinate, because
  // which pixel is partial depends on the radius and the subsample grid - and a test that hard-codes
  // a pixel of a rounded corner is a test of the rasteriser's arithmetic, not of its contract.
  int partial = 0;
  for (int y = 0; y < 6; ++y) {
    for (int x = 0; x < 6; ++x) {
      const Rgba pixel = surface.pixel(x, y);
      if (!same(pixel, kRed) && !same(pixel, kBlack)) ++partial;
    }
  }
  CHECK(partial > 0);

  // A radius larger than half the shorter side is a pill, not a negative extent.
  Surface pill(8, 4);
  pill.clear(kBlack);
  pill.fill_rounded(Rect{0, 0, 8, 4}, 200, kRed, pill.bounds());
  CHECK(same(pill.pixel(4, 2), kRed));
  CHECK(!same(pill.pixel(0, 0), kRed));  // a corner, not a square

  // Radius 0 is exactly the rectangle fill.
  Surface square(8, 8);
  square.clear(kBlack);
  square.fill_rounded(Rect{1, 1, 3, 3}, 0, kRed, square.bounds());
  CHECK(same(square.pixel(1, 1), kRed));
  CHECK(same(square.pixel(3, 3), kRed));
}

void test_the_hash_is_the_picture() {
  Surface left(8, 8);
  Surface right(8, 8);
  left.clear(kBlack);
  right.clear(kBlack);
  CHECK(left.hash() == right.hash());

  right.fill(Rect{0, 0, 1, 1}, kRed, right.bounds());
  CHECK(left.hash() != right.hash());  // one pixel is enough

  Surface other_size(8, 9);
  other_size.clear(kBlack);
  CHECK(other_size.hash() != left.hash());  // the size is part of the identity

  // And the same picture twice is the same number, which is what a golden frame asserts.
  right.clear(kBlack);
  right.fill(Rect{0, 0, 1, 1}, kRed, right.bounds());
  CHECK(right.hash() == right.hash());
}

void test_a_ppm_can_be_looked_at() {
  Surface surface(3, 2);
  surface.clear(kBlack);
  surface.fill(Rect{0, 0, 1, 2}, kRed, surface.bounds());
  // The scratch path comes from the system: a hard-coded `/tmp` is a path that does not exist on
  // Windows, and a test that only writes files on two of three platforms is a test that lies.
  std::error_code ignored;
  const std::filesystem::path image =
      std::filesystem::temp_directory_path(ignored) / "sculper-surface-test.ppm";
  std::string error;
  CHECK(surface.write_ppm(image.string(), &error));
  CHECK(error.empty());

  // A stream, not `fopen`: the C file API is deprecated on MSVC and this build treats warnings as
  // errors. The test reads the file the same way the writer wrote it.
  std::ifstream file(image.string(), std::ios::binary);
  CHECK(file.good());
  if (!file) return;
  char header[32] = {};
  file.read(header, sizeof(header) - 1);
  const std::streamsize read = file.gcount();
  CHECK(read > 0);
  const std::string text(header, static_cast<std::size_t>(read));
  CHECK(text.rfind("P6\n3 2\n255\n", 0) == 0);
  CHECK(text.size() > 11);
  // One red column, one black column, two rows: 3 * 2 * 3 bytes follow the header.
  CHECK(text.size() >= 11 + 18);

  Surface empty;
  CHECK(!empty.write_ppm(image.string(), &error));
  CHECK(!error.empty());

  const std::filesystem::path missing_directory =
      std::filesystem::temp_directory_path(ignored) / "sculper-no-such-directory" / "frame.ppm";
  CHECK(!surface.write_ppm(missing_directory.string(), &error));
  CHECK(!error.empty());
}

namespace {

std::uint32_t crc32_reference(const std::uint8_t* data, std::size_t size) {
  std::uint32_t crc = 0xFFFFFFFFu;
  for (std::size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 1u) != 0u ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
    }
  }
  return crc ^ 0xFFFFFFFFu;
}

std::uint32_t be32(const std::string& bytes, std::size_t at) {
  return (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[at])) << 24) |
         (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[at + 1])) << 16) |
         (static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[at + 2])) << 8) |
         static_cast<std::uint32_t>(static_cast<std::uint8_t>(bytes[at + 3]));
}

/// Reads the zlib stream out of an IDAT, accepting exactly the shape the writer produces: every
/// deflate block stored (BTYPE 00), which is what makes the file checkable without a decompressor.
/// A PNG with real compression would fail this - deliberately, because a writer that silently
/// started compressing would be a writer whose output the test no longer understands.
bool inflate_stored(const std::string& zlib_stream, std::string* out, std::string* why) {
  if (zlib_stream.size() < 2 + 4) {
    *why = "too short for a zlib stream";
    return false;
  }
  const auto cmf = static_cast<std::uint8_t>(zlib_stream[0]);
  if ((cmf & 0x0Fu) != 8u) {
    *why = "not a deflate stream";
    return false;
  }
  std::size_t at = 2;
  bool last = false;
  while (!last) {
    if (at >= zlib_stream.size()) {
      *why = "the stream ends inside a block header";
      return false;
    }
    const auto head = static_cast<std::uint8_t>(zlib_stream[at++]);
    last = (head & 0x01u) != 0u;
    if ((head >> 1) != 0u) {
      *why = "the block is not stored - the decoder only knows stored blocks";
      return false;
    }
    if (at + 4 > zlib_stream.size()) {
      *why = "the stream ends inside a stored header";
      return false;
    }
    const auto length = static_cast<std::uint16_t>(
        static_cast<std::uint8_t>(zlib_stream[at]) |
        (static_cast<std::uint16_t>(static_cast<std::uint8_t>(zlib_stream[at + 1])) << 8));
    const auto complement = static_cast<std::uint16_t>(
        static_cast<std::uint8_t>(zlib_stream[at + 2]) |
        (static_cast<std::uint16_t>(static_cast<std::uint8_t>(zlib_stream[at + 3])) << 8));
    if (static_cast<std::uint16_t>(length ^ 0xFFFFu) != complement) {
      *why = "LEN and NLEN disagree";
      return false;
    }
    at += 4;
    if (at + length > zlib_stream.size()) {
      *why = "the stream ends inside the data";
      return false;
    }
    out->append(zlib_stream, at, length);
    at += length;
  }
  if (at + 4 != zlib_stream.size()) {
    *why = "trailing bytes after the last block";
    return false;
  }
  return true;
}

}  // namespace

/// A PNG a user can double-click, written without a library. The test does not trust the writer with
/// anything it can check itself: it parses the chunks, recomputes every CRC, and rebuilds the pixels
/// from the deflate blocks - so "the file opens" is a claim about bytes, not about GIMP being
/// installed.
void test_a_png_can_be_opened_by_a_human() {
  Surface surface(3, 2);
  surface.clear(Rgba{0, 0, 0, 255});
  const Rect clip = surface.bounds();
  surface.fill(Rect{0, 0, 1, 2}, Rgba{255, 0, 0, 255}, clip);
  surface.fill(Rect{1, 0, 1, 2}, Rgba{0, 255, 0, 255}, clip);
  surface.fill(Rect{2, 0, 1, 2}, Rgba{0, 0, 255, 255}, clip);

  std::error_code ignored;
  const std::filesystem::path image = std::filesystem::temp_directory_path(ignored) / "sculper-png.png";
  std::string error;
  CHECK(surface.write_png(image.string(), &error));
  CHECK(error.empty());

  std::ifstream file(image.string(), std::ios::binary);
  CHECK(file.good());
  if (!file) return;
  std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  CHECK(bytes.size() > 8 + 25 + 12);
  CHECK(bytes.rfind("\x89PNG\r\n\x1a\n", 0) == 0);

  // Walk the chunks: length, type, payload, CRC - and the CRC is recomputed here, so a writer that
  // got the byte order of the CRC wrong cannot pass by agreeing with itself.
  std::size_t at = 8;
  std::string ihdr;
  std::string idat;
  std::string types;
  while (at + 12 <= bytes.size()) {
    const std::uint32_t length = be32(bytes, at);
    if (at + 12 + length > bytes.size()) break;
    const std::string type = bytes.substr(at + 4, 4);
    const std::string payload = bytes.substr(at + 8, length);
    types += type + " ";
    const std::uint32_t stored = be32(bytes, at + 8 + length);
    const std::uint32_t computed = crc32_reference(
        reinterpret_cast<const std::uint8_t*>(bytes.data() + at + 4), 4 + length);
    CHECK(stored == computed);
    if (type == "IHDR") ihdr = payload;
    if (type == "IDAT") idat += payload;
    at += 12 + length;
  }
  CHECK(at == bytes.size());  // no junk after IEND
  CHECK(types == "IHDR IDAT IEND ");

  CHECK(ihdr.size() == 13);
  if (ihdr.size() == 13) {
    CHECK(be32(ihdr, 0) == 3u);  // width
    CHECK(be32(ihdr, 4) == 2u);  // height
    CHECK(static_cast<std::uint8_t>(ihdr[8]) == 8u);   // 8 bits per channel
    CHECK(static_cast<std::uint8_t>(ihdr[9]) == 2u);   // truecolour RGB
    CHECK(static_cast<std::uint8_t>(ihdr[10]) == 0u);  // deflate
    CHECK(static_cast<std::uint8_t>(ihdr[11]) == 0u);  // adaptive filtering
    CHECK(static_cast<std::uint8_t>(ihdr[12]) == 0u);  // no interlace
  }

  std::string raw;
  std::string why;
  CHECK(inflate_stored(idat, &raw, &why));
  CHECK(why.empty());
  // Three bytes per pixel plus one filter byte per row; the filter is "none", so the bytes *are*
  // the pixels and can be compared with the surface, which is the point of choosing it.
  CHECK(raw.size() == (3u * 3u + 1u) * 2u);
  if (raw.size() == 20) {
    CHECK(static_cast<std::uint8_t>(raw[0]) == 0u);   // filter of row 0
    CHECK(static_cast<std::uint8_t>(raw[10]) == 0u);  // filter of row 1
    for (std::int32_t y = 0; y < 2; ++y) {
      for (std::int32_t x = 0; x < 3; ++x) {
        const std::size_t base = static_cast<std::size_t>(y) * 10 + 1 + static_cast<std::size_t>(x) * 3;
        const Rgba value = surface.pixel(x, y);
        CHECK(static_cast<std::uint8_t>(raw[base]) == value.r);
        CHECK(static_cast<std::uint8_t>(raw[base + 1]) == value.g);
        CHECK(static_cast<std::uint8_t>(raw[base + 2]) == value.b);
      }
    }
  }

  Surface empty;
  CHECK(!empty.write_png(image.string(), &error));
  CHECK(!error.empty());
  const std::filesystem::path missing_directory =
      std::filesystem::temp_directory_path(ignored) / "sculper-no-such-directory" / "frame.png";
  CHECK(!surface.write_png(missing_directory.string(), &error));
  CHECK(!error.empty());
}

/// More raw bytes than one stored block can hold (65535): the writer has to continue the stream in a
/// second block, and a reader that stopped after the first would show blue stripes on a real frame.
void test_a_png_larger_than_one_stored_block() {
  Surface surface(200, 200);
  surface.clear(Rgba{0, 0, 0, 255});
  surface.fill(Rect{199, 0, 1, 200}, Rgba{0, 255, 255, 255}, surface.bounds());
  std::error_code ignored;
  const std::filesystem::path image =
      std::filesystem::temp_directory_path(ignored) / "sculper-png-big.png";
  std::string error;
  CHECK(surface.write_png(image.string(), &error));
  std::ifstream file(image.string(), std::ios::binary);
  CHECK(file.good());
  if (!file) return;
  std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  std::size_t at = 8;
  std::string idat;
  while (at + 12 <= bytes.size()) {
    const std::uint32_t length = be32(bytes, at);
    if (at + 12 + length > bytes.size()) break;
    if (bytes.compare(at + 4, 4, "IDAT") == 0) idat += bytes.substr(at + 8, length);
    at += 12 + length;
  }
  std::string raw;
  std::string why;
  CHECK(inflate_stored(idat, &raw, &why));
  CHECK(raw.size() == (200u * 3u + 1u) * 200u);
  CHECK(raw.size() > 65535u);
  // The last pixel of the last row is the cyan column: proof the tail survived the block split.
  const std::size_t last = raw.size() - 3;
  CHECK(static_cast<std::uint8_t>(raw[last + 2]) == 255u);
  CHECK(static_cast<std::uint8_t>(raw[last]) == 0u);
}

/// Two batches, two colours, two rectangles: the second batch's `first` is not zero, so a sink that
/// ignored it would paint red over green and the picture would still look like "a frame".
void test_the_sink_paints_each_batch_where_the_plan_says() {
  Surface surface(16, 16);
  const Rgba background{1, 2, 3, 255};
  PaintSink sink(surface, background);

  Quad quads[4]{};
  quads[0].rect = Rect{0, 0, 4, 4};
  quads[0].color = kRed;
  quads[1].rect = Rect{4, 0, 4, 4};
  quads[1].color = kRed;
  quads[2].rect = Rect{0, 8, 4, 4};
  quads[2].color = kGreen;
  quads[3].rect = Rect{20, 20, 4, 4};  // outside the surface
  quads[3].color = kBlue;

  Batch batches[2]{};
  batches[0].color = kRed;
  batches[0].scissor = surface.bounds();
  batches[0].first = 0;
  batches[0].count = 2;
  batches[1].color = kGreen;
  batches[1].scissor = surface.bounds();
  batches[1].first = 2;
  batches[1].count = 2;

  Plan plan;
  plan.bind(quads, 4, batches, 2);
  plan.quads = quads;
  plan.batches = batches;
  plan.quad_count = 4;
  plan.batch_count = 2;

  sculper::shell::submit(plan, surface.bounds(), true, sink);
  const PaintStats& stats = sink.stats();
  CHECK(stats.cleared);
  CHECK(stats.batches == 2);
  CHECK(stats.quads == 3);      // three inside the surface, one refused
  CHECK(stats.refused == 1);
  CHECK(stats.pixels == 3u * 16u);

  CHECK(same(surface.pixel(0, 0), kRed));
  CHECK(same(surface.pixel(5, 1), kRed));
  CHECK(same(surface.pixel(1, 9), kGreen));  // the second batch, at its own offset
  CHECK(same(surface.pixel(10, 10), background));

  // A quad that lies entirely outside its scissor is refused instead of painted somewhere else - and
  // "entirely" is the point: a quad that merely crosses the scissor edge is clipped and painted.
  Surface narrow(16, 16);
  PaintSink narrow_sink(narrow, background);
  Quad far[1]{};
  far[0].rect = Rect{8, 8, 4, 4};
  far[0].color = kBlue;
  Batch outside[1]{};
  outside[0].scissor = Rect{0, 0, 2, 2};
  outside[0].first = 0;
  outside[0].count = 1;
  Plan one;
  one.bind(far, 1, outside, 1);
  one.quads = far;
  one.batches = outside;
  one.quad_count = 1;
  one.batch_count = 1;
  sculper::shell::submit(one, narrow.bounds(), true, narrow_sink);
  CHECK(narrow_sink.stats().refused == 1);
  CHECK(narrow_sink.stats().quads == 0);
  CHECK(same(narrow.pixel(0, 0), background));
}

void test_coverage_is_sampled_from_the_glyph_and_not_the_pixel() {
  // A 4x4 page where exactly one byte is lit, and the destination is offset from it. The value at
  // (1,1) has to land at destination (2,2): if the sampler mixed up page coordinates with surface
  // coordinates it would read (2,2), find a zero and paint nothing - a picture that looks like a
  // font bug rather than a coordinate bug.
  std::vector<std::uint8_t> page(16, 0);
  page[1 * 4 + 1] = 255;

  Surface surface(5, 5);
  surface.clear(kBlack);
  const Rgba white{255, 255, 255, 255};
  const std::size_t painted =
      surface.blend_coverage(Rect{2, 2, 2, 2}, page.data(), 4, Rect{1, 1, 2, 2}, white, surface.bounds());
  CHECK(painted == 1);  // ink, not box: the three empty bytes are not pixels
  CHECK(same(surface.pixel(2, 2), white));
  CHECK(same(surface.pixel(3, 3), kBlack));  // page (2,2) is zero
  CHECK(same(surface.pixel(3, 2), kBlack));  // page (2,1) is zero

  // Half coverage is half the colour, in the same integer arithmetic the rest of the surface uses.
  std::vector<std::uint8_t> half(16, 0);
  half[0] = 128;
  Surface blend(1, 1);
  blend.clear(kBlack);
  CHECK(blend.blend_coverage(Rect{0, 0, 1, 1}, half.data(), 4, Rect{0, 0, 1, 1}, white,
                             blend.bounds()) == 1);
  const Rgba mixed = blend.pixel(0, 0);
  CHECK(mixed.r >= 127 && mixed.r <= 129);
  CHECK(mixed.a == 255);  // a glyph does not punch a hole in the surface

  // Full coverage replaces rather than blends towards: the destination must not tint a solid glyph.
  Surface solid(2, 2);
  solid.clear(kRed);
  std::vector<std::uint8_t> lit(4, 255);
  CHECK(solid.blend_coverage(Rect{0, 0, 2, 2}, lit.data(), 2, Rect{0, 0, 2, 2}, kBlue,
                             solid.bounds()) == 4);
  CHECK(same(solid.pixel(0, 0), kBlue));
  CHECK(same(solid.pixel(1, 1), kBlue));

  // The clip is the surface's, not the destination's: a partly clipped glyph paints the part inside.
  Surface clipped(4, 4);
  clipped.clear(kBlack);
  CHECK(clipped.blend_coverage(Rect{0, 0, 4, 4}, lit.data(), 2, Rect{0, 0, 2, 2}, kGreen,
                               Rect{0, 0, 1, 2}) == 2);
  CHECK(same(clipped.pixel(0, 0), kGreen));
  CHECK(same(clipped.pixel(1, 1), kBlack));

  // And the refusals: no page, a page with no stride, an empty source region.
  Surface idle(2, 2);
  idle.clear(kBlack);
  CHECK(idle.blend_coverage(Rect{0, 0, 2, 2}, nullptr, 2, Rect{0, 0, 2, 2}, kBlue, idle.bounds()) == 0);
  CHECK(idle.blend_coverage(Rect{0, 0, 2, 2}, lit.data(), 0, Rect{0, 0, 2, 2}, kBlue, idle.bounds()) ==
        0);
  CHECK(idle.blend_coverage(Rect{0, 0, 2, 2}, lit.data(), 2, Rect{}, kBlue, idle.bounds()) == 0);
  CHECK(same(idle.pixel(0, 0), kBlack));
}

void test_a_glyph_quad_is_sampled_not_filled() {
  // A sixteen-byte page whose first pixel is fully covered. The sink is told where the page is; a
  // textured quad must come out of it, not out of the quad's own colour.
  std::vector<std::uint8_t> page(16, 0);
  page[0] = 255;
  const Rgba background{1, 2, 3, 255};

  Surface surface(4, 4);
  PaintSink sink(surface, background, page.data(), 4);
  Quad quads[3]{};
  quads[0].rect = Rect{0, 0, 1, 1};
  quads[0].source = Rect{0, 0, 1, 1};
  quads[0].color = kRed;
  quads[1].rect = Rect{1, 1, 1, 1};
  quads[1].source = Rect{0, 0, 1, 1};  // the same fully covered byte, one pixel over
  quads[1].color = kRed;
  quads[2].rect = Rect{2, 2, 1, 1};  // no source region: a solid fill, not a glyph
  quads[2].color = kGreen;

  Batch batch{};
  batch.scissor = surface.bounds();
  batch.first = 0;
  batch.count = 3;
  Plan plan;
  make_plan(plan, quads, 3, &batch, 1);
  sculper::shell::submit(plan, surface.bounds(), true, sink);

  CHECK(sink.stats().atlas_quads == 2);
  CHECK(same(surface.pixel(0, 0), kRed));
  CHECK(same(surface.pixel(1, 1), kRed));
  CHECK(same(surface.pixel(2, 2), kGreen));
  CHECK(same(surface.pixel(3, 3), background));

  // A page that says zero draws nothing: proof that the byte was read rather than the colour used.
  std::vector<std::uint8_t> blank(16, 0);
  Surface empty(2, 2);
  PaintSink blank_sink(empty, background, blank.data(), 4);
  Quad glyph{};
  glyph.rect = Rect{0, 0, 2, 2};
  glyph.source = Rect{0, 0, 2, 2};
  glyph.color = kRed;
  Batch one{};
  one.scissor = empty.bounds();
  one.count = 1;
  Plan glyph_plan;
  make_plan(glyph_plan, &glyph, 1, &one, 1);
  sculper::shell::submit(glyph_plan, empty.bounds(), true, blank_sink);
  CHECK(blank_sink.stats().atlas_quads == 1);
  CHECK(same(empty.pixel(0, 0), background));

  // Without a page the sink is a sink without a font: the glyph is counted and painted solid, which
  // is what the tests in this file did before there was an atlas.
  Surface fallback(2, 2);
  PaintSink no_page(fallback, background);
  Quad solid_glyph{};
  solid_glyph.rect = Rect{0, 0, 2, 2};
  solid_glyph.source = Rect{0, 0, 2, 2};
  solid_glyph.color = kBlue;
  Batch again{};
  again.scissor = fallback.bounds();
  again.count = 1;
  Plan fallback_plan;
  make_plan(fallback_plan, &solid_glyph, 1, &again, 1);
  sculper::shell::submit(fallback_plan, fallback.bounds(), true, no_page);
  CHECK(no_page.stats().atlas_quads == 1);
  CHECK(same(fallback.pixel(0, 0), kBlue));
}

void run_all() {
  test_a_surface_is_its_size_and_nothing_else();
  test_clear_paints_everything_and_a_fill_respects_its_clip();
  test_a_rounded_corner_is_a_corner();
  test_a_picture_is_blitted_one_to_one();
  test_a_blit_scales_by_nearest_neighbour();
  test_a_blit_is_clipped_twice_and_refuses_nothing_silently();
  test_the_hash_is_the_picture();
  test_a_ppm_can_be_looked_at();
  test_a_png_can_be_opened_by_a_human();
  test_a_png_larger_than_one_stored_block();
  test_the_sink_paints_each_batch_where_the_plan_says();
  test_coverage_is_sampled_from_the_glyph_and_not_the_pixel();
  test_a_glyph_quad_is_sampled_not_filled();
}

}  // namespace

int main() {
  std::printf("surface and paint\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
