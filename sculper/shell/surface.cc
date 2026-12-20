// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "surface.h"

#include <algorithm>
#include <fstream>
#include <string>
#include <unordered_set>
#include <vector>

namespace sculper::shell {
namespace {

/// 4x4 subsamples per pixel: 16 positions, each worth 1/16 coverage. Enough for a corner at 100 %,
/// and small enough that a frame of an editor is cheap to produce on a CI machine without a GPU.
constexpr std::uint32_t kSubSamples = 4;
constexpr std::uint32_t kCoverageOne = kSubSamples * kSubSamples;

/// How much of pixel `(x, y)` lies inside a rounded rectangle, in sixteenths.
///
/// Only the four corner squares can have partial pixels; everywhere else the answer is the rectangle
/// test. Inside a corner square a subsample counts when it lies within `radius` of the corner's
/// centre, so a 1-pixel radius still looks like a corner instead of a missing pixel. All of it is
/// integer arithmetic in eighths of a pixel, which is what makes the result identical on every
/// compiler.
std::uint32_t corner_coverage(std::int32_t x, std::int32_t y, const Rect& rect, std::int32_t radius) {
  if (radius <= 0) return kCoverageOne;
  const std::int32_t right = rect.right();
  const std::int32_t bottom = rect.bottom();

  const bool near_left = x < rect.x + radius;
  const bool near_right = x >= right - radius;
  const bool near_top = y < rect.y + radius;
  const bool near_bottom = y >= bottom - radius;
  if (!((near_left || near_right) && (near_top || near_bottom))) return kCoverageOne;

  const std::int32_t centre_x = near_left ? rect.x + radius : right - radius;
  const std::int32_t centre_y = near_top ? rect.y + radius : bottom - radius;
  const std::int64_t limit = static_cast<std::int64_t>(radius) * 8;
  const std::int64_t limit_squared = limit * limit;

  std::uint32_t inside = 0;
  for (std::int32_t sample_y = 0; sample_y < static_cast<std::int32_t>(kSubSamples); ++sample_y) {
    for (std::int32_t sample_x = 0; sample_x < static_cast<std::int32_t>(kSubSamples); ++sample_x) {
      const std::int64_t dx = static_cast<std::int64_t>(x - centre_x) * 8 + (2 * sample_x + 1);
      const std::int64_t dy = static_cast<std::int64_t>(y - centre_y) * 8 + (2 * sample_y + 1);
      if (dx * dx + dy * dy <= limit_squared) ++inside;
    }
  }
  return inside;
}

}  // namespace

Surface::Surface(std::int32_t width, std::int32_t height)
    : width_(width > 0 ? width : 0), height_(height > 0 ? height : 0) {
  pixels_.assign(static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_) * 4, 0);
}

void Surface::clear(const Rgba& color) {
  for (std::size_t index = 0; index < pixels_.size(); index += 4) {
    pixels_[index + 0] = color.r;
    pixels_[index + 1] = color.g;
    pixels_[index + 2] = color.b;
    pixels_[index + 3] = color.a;
  }
}

void Surface::blend_pixel(std::int32_t x, std::int32_t y, const Rgba& color,
                          std::uint32_t coverage) {
  if (x < 0 || y < 0 || x >= width_ || y >= height_) return;
  const std::size_t at = offset(x, y);
  if (coverage >= kCoverageOne) {
    pixels_[at + 0] = color.r;
    pixels_[at + 1] = color.g;
    pixels_[at + 2] = color.b;
    pixels_[at + 3] = color.a;
    return;
  }
  // Sources are premultiplied, so covering a pixel with part of a colour is multiplicative in every
  // channel - including alpha, which is what keeps a rounded corner from darkening the pixel behind
  // it. Integer only: `src * coverage / 16` and `dst * (255 - a_eff) / 255`.
  const std::uint32_t alpha = (static_cast<std::uint32_t>(color.a) * coverage) / kCoverageOne;
  const std::uint32_t keep = 255u - alpha;
  const std::uint8_t channels[4] = {color.r, color.g, color.b, color.a};
  for (std::size_t channel = 0; channel < 4; ++channel) {
    const std::uint32_t source = (static_cast<std::uint32_t>(channels[channel]) * coverage) / kCoverageOne;
    const std::uint32_t destination = (static_cast<std::uint32_t>(pixels_[at + channel]) * keep) / 255u;
    const std::uint32_t value = source + destination;
    pixels_[at + channel] = static_cast<std::uint8_t>(value > 255u ? 255u : value);
  }
}

std::size_t Surface::blend_coverage(const Rect& destination, const std::uint8_t* page,
                                    std::int32_t stride, const Rect& source, const Rgba& color,
                                    const Rect& clip) {
  if (page == nullptr || stride <= 0 || source.empty()) return 0;
  Rect area = intersect(intersect(destination, clip), bounds());
  // The source region is a slot in an atlas: the pixel to its right is the next glyph. A destination
  // clipped on the left must not read the slot before this one, and one clipped on the right must
  // not read the next - so the area is narrowed to where `source` still covers it, rather than the
  // sample being clamped (a clamped sample would smear the edge column across a clipped glyph).
  area.x = std::max(area.x, destination.x);
  area.y = std::max(area.y, destination.y);
  area.w = std::min(area.right(), destination.x + source.w) - area.x;
  area.h = std::min(area.bottom(), destination.y + source.h) - area.y;
  if (area.empty()) return 0;
  // 255 steps, not the 16 of the corner squares: a corner is a shape, a glyph edge is a shape *and*
  // its antialiasing, and quantising it to sixteen levels is what makes small text look chiselled.
  // The return value is ink: pixels whose coverage was not zero. A glyph's box is mostly empty and
  // counting the box would make `paint.pixels` say something about the layout instead of the picture.
  std::size_t touched = 0;
  for (std::int32_t y = area.y; y < area.bottom(); ++y) {
    const std::int32_t source_y = source.y + (y - destination.y);
    for (std::int32_t x = area.x; x < area.right(); ++x) {
      const std::int32_t source_x = source.x + (x - destination.x);
      if (source_y < 0 || source_x < 0) continue;
      const auto coverage = static_cast<std::uint32_t>(page[static_cast<std::size_t>(source_y) *
                                                          static_cast<std::size_t>(stride) +
                                                          static_cast<std::size_t>(source_x)]);
      if (coverage == 0) continue;
      const std::size_t at = offset(x, y);
      if (coverage >= 255u) {
        pixels_[at + 0] = color.r;
        pixels_[at + 1] = color.g;
        pixels_[at + 2] = color.b;
        pixels_[at + 3] = color.a;
        ++touched;
        continue;
      }
      const std::uint32_t alpha = (static_cast<std::uint32_t>(color.a) * coverage) / 255u;
      const std::uint32_t keep = 255u - alpha;
      const std::uint8_t channels[4] = {color.r, color.g, color.b, color.a};
      for (std::size_t channel = 0; channel < 4; ++channel) {
        const std::uint32_t value =
            (static_cast<std::uint32_t>(channels[channel]) * coverage) / 255u +
            (static_cast<std::uint32_t>(pixels_[at + channel]) * keep) / 255u;
        pixels_[at + channel] = static_cast<std::uint8_t>(value > 255u ? 255u : value);
      }
      ++touched;
    }
  }
  return touched;
}

std::size_t Surface::blit(const Surface& source, const Rect& destination, const Rect& clip) {
  if (!valid() || !source.valid() || destination.empty()) return 0;
  const Rect area = intersect(intersect(destination, clip), bounds());
  if (area.empty()) return 0;
  // Nearest-neighbour, in 16.16 fixed point: the source pixel of a destination pixel is a step, not a
  // division. A picture that is rendered small and shown large looks blocky on purpose - it is a
  // reference renderer's preview, and a smooth one would hide which resolution produced it. The
  // division happens twice per blit instead of twice per pixel, which is the difference between a
  // blit that costs a millisecond and one that costs a frame at 900x600.
  const std::int32_t step_x = static_cast<std::int32_t>(
      (static_cast<std::int64_t>(source.width()) << 16) / destination.w);
  const std::int32_t step_y = static_cast<std::int32_t>(
      (static_cast<std::int64_t>(source.height()) << 16) / destination.h);
  const std::uint8_t* source_pixels = source.data();
  const std::size_t source_width = static_cast<std::size_t>(source.width());
  std::size_t written = 0;
  std::int32_t source_y_fixed = (area.y - destination.y) * step_y;
  for (std::int32_t y = area.y; y < area.bottom(); ++y, source_y_fixed += step_y) {
    std::int32_t source_y = source_y_fixed >> 16;
    if (source_y >= source.height()) source_y = source.height() - 1;
    if (source_y < 0) source_y = 0;
    const std::uint8_t* row = source_pixels + static_cast<std::size_t>(source_y) * source_width * 4;
    std::int32_t source_x_fixed = (area.x - destination.x) * step_x;
    std::size_t to = offset(area.x, y);
    for (std::int32_t x = area.x; x < area.right(); ++x, source_x_fixed += step_x, to += 4) {
      std::int32_t source_x = source_x_fixed >> 16;
      if (source_x >= source.width()) source_x = source.width() - 1;
      if (source_x < 0) source_x = 0;
      const std::size_t from = static_cast<std::size_t>(source_x) * 4;
      pixels_[to + 0] = row[from + 0];
      pixels_[to + 1] = row[from + 1];
      pixels_[to + 2] = row[from + 2];
      pixels_[to + 3] = 255;  // the picture is opaque: it is what the camera saw
      ++written;
    }
  }
  return written;
}

std::size_t Surface::fill(const Rect& rect, const Rgba& color, const Rect& clip) {
  const Rect area = intersect(intersect(rect, clip), bounds());
  if (area.empty()) return 0;
  for (std::int32_t y = area.y; y < area.bottom(); ++y) {
    for (std::int32_t x = area.x; x < area.right(); ++x) {
      blend_pixel(x, y, color, kCoverageOne);
    }
  }
  return static_cast<std::size_t>(area.w) * static_cast<std::size_t>(area.h);
}

std::size_t Surface::fill_rounded(const Rect& rect, std::uint16_t radius, const Rgba& color,
                                  const Rect& clip) {
  const Rect area = intersect(intersect(rect, clip), bounds());
  if (area.empty()) return 0;
  const std::int32_t edge = std::min<std::int32_t>(
      static_cast<std::int32_t>(radius), std::min(rect.w, rect.h) / 2);
  std::size_t touched = 0;
  for (std::int32_t y = area.y; y < area.bottom(); ++y) {
    for (std::int32_t x = area.x; x < area.right(); ++x) {
      const std::uint32_t coverage = corner_coverage(x, y, rect, edge);
      if (coverage == 0) continue;
      blend_pixel(x, y, color, coverage);
      ++touched;
    }
  }
  return touched;
}

Rgba Surface::pixel(std::int32_t x, std::int32_t y) const {
  if (x < 0 || y < 0 || x >= width_ || y >= height_) return Rgba{0, 0, 0, 0};
  const std::size_t at = offset(x, y);
  return Rgba{pixels_[at + 0], pixels_[at + 1], pixels_[at + 2], pixels_[at + 3]};
}

std::uint64_t Surface::hash() const {
  std::uint64_t value = 1469598103934665603ull;  // FNV-1a, 64 bit
  const auto feed = [&value](std::uint64_t byte) {
    value ^= byte;
    value *= 1099511628211ull;
  };
  for (const std::uint8_t byte : pixels_) feed(byte);
  for (int shift = 0; shift < 32; shift += 8) {
    feed(static_cast<std::uint64_t>(static_cast<std::uint32_t>(width_) >> shift) & 0xFFu);
    feed(static_cast<std::uint64_t>(static_cast<std::uint32_t>(height_) >> shift) & 0xFFu);
  }
  return value;
}

std::size_t Surface::distinct_colours(std::size_t limit) const {
  std::unordered_set<std::uint32_t> seen;
  seen.reserve(limit < 4096 ? limit * 2 : 8192);
  for (std::size_t index = 0; index < pixels_.size(); index += 4) {
    const std::uint32_t colour = (static_cast<std::uint32_t>(pixels_[index + 0]) << 24) |
                                 (static_cast<std::uint32_t>(pixels_[index + 1]) << 16) |
                                 (static_cast<std::uint32_t>(pixels_[index + 2]) << 8) |
                                 static_cast<std::uint32_t>(pixels_[index + 3]);
    seen.insert(colour);
    if (seen.size() >= limit) break;
  }
  return seen.size();
}

bool Surface::write_ppm(const std::string& path, std::string* error) const {
  if (!valid()) {
    if (error != nullptr) *error = "the surface is empty";
    return false;
  }
  // A stream, not `fopen`: the C file API is deprecated on MSVC, and this build treats warnings as
  // errors - the same finding that took a plugin check red two steps ago.
  std::ofstream file(path, std::ios::binary);
  if (!file) {
    if (error != nullptr) *error = "the file could not be opened for writing";
    return false;
  }
  file << "P6\n" << width_ << " " << height_ << "\n255\n";
  // Premultiplied to straight for the viewer: a PPM has no alpha, and a premultiplied dark panel
  // would read as a washed-out one. Over black, that is exactly the RGB; over anything else the
  // caller sees the composite against the surface's own background, which is what a screenshot is.
  std::vector<std::uint8_t> row;
  row.reserve(static_cast<std::size_t>(width_) * 3);
  for (std::int32_t y = 0; y < height_; ++y) {
    row.clear();
    for (std::int32_t x = 0; x < width_; ++x) {
      const Rgba value = pixel(x, y);
      row.push_back(value.r);
      row.push_back(value.g);
      row.push_back(value.b);
    }
    file.write(reinterpret_cast<const char*>(row.data()),
               static_cast<std::streamsize>(row.size()));
    if (!file) {
      if (error != nullptr) *error = "the image could not be written to the end";
      return false;
    }
  }
  file.flush();
  if (!file) {
    if (error != nullptr) *error = "the file could not be closed";
    return false;
  }
  return true;
}

namespace {

std::uint32_t crc32_of(const std::uint8_t* data, std::size_t size) {
  static std::uint32_t table[256];
  static bool built = false;
  if (!built) {
    for (std::uint32_t i = 0; i < 256; ++i) {
      std::uint32_t value = i;
      for (int bit = 0; bit < 8; ++bit) {
        value = (value & 1u) != 0u ? (value >> 1) ^ 0xEDB88320u : value >> 1;
      }
      table[i] = value;
    }
    built = true;
  }
  std::uint32_t crc = 0xFFFFFFFFu;
  for (std::size_t i = 0; i < size; ++i) {
    crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
  }
  return crc ^ 0xFFFFFFFFu;
}

void put_be32(std::string& out, std::uint32_t value) {
  out.push_back(static_cast<char>((value >> 24) & 0xFFu));
  out.push_back(static_cast<char>((value >> 16) & 0xFFu));
  out.push_back(static_cast<char>((value >> 8) & 0xFFu));
  out.push_back(static_cast<char>(value & 0xFFu));
}

void put_chunk(std::string& out, const char* type, const std::string& payload) {
  put_be32(out, static_cast<std::uint32_t>(payload.size()));
  const std::size_t start = out.size();
  out.append(type, 4);
  out += payload;
  const std::uint8_t* bytes = reinterpret_cast<const std::uint8_t*>(out.data() + start);
  put_be32(out, crc32_of(bytes, 4 + payload.size()));
}

/// A zlib stream whose deflate blocks are all "stored" (BTYPE 00): no Huffman tables, no matcher,
/// nothing that could differ between two compilers. `deflate` is only required to *offer* this.
std::string zlib_stored(const std::string& raw) {
  std::string out;
  out.push_back(static_cast<char>(0x78));  // CM 8 (deflate), CINFO 7 (32 KiB window)
  out.push_back(static_cast<char>(0x01));  // no dictionary, fastest level
  std::size_t offset = 0;
  constexpr std::size_t kMaxBlock = 65535;
  do {
    const std::size_t size = raw.size() - offset < kMaxBlock ? raw.size() - offset : kMaxBlock;
    const bool last = offset + size >= raw.size();
    out.push_back(static_cast<char>(last ? 1 : 0));
    out.push_back(static_cast<char>(size & 0xFFu));
    out.push_back(static_cast<char>((size >> 8) & 0xFFu));
    out.push_back(static_cast<char>((~size) & 0xFFu));
    out.push_back(static_cast<char>(((~size) >> 8) & 0xFFu));
    out.append(raw, offset, size);
    offset += size;
  } while (offset < raw.size());
  std::uint32_t a = 1;
  std::uint32_t b = 0;
  for (std::size_t i = 0; i < raw.size(); ++i) {
    a = (a + static_cast<std::uint8_t>(raw[i])) % 65521u;
    b = (b + a) % 65521u;
  }
  put_be32(out, (b << 16) | a);
  return out;
}

}  // namespace

bool Surface::write_png(const std::string& path, std::string* error) const {
  if (!valid()) {
    if (error != nullptr) *error = "the surface is empty";
    return false;
  }
  std::ofstream file(path, std::ios::binary);
  if (!file) {
    if (error != nullptr) *error = "the file could not be opened for writing";
    return false;
  }
  std::string raw;
  const std::size_t stride = static_cast<std::size_t>(width_) * 3 + 1;  // one filter byte per row
  raw.reserve(stride * static_cast<std::size_t>(height_));
  for (std::int32_t y = 0; y < height_; ++y) {
    raw.push_back('\0');  // filter: none, so the bytes are the pixels and a test can compare them
    for (std::int32_t x = 0; x < width_; ++x) {
      const Rgba value = pixel(x, y);
      raw.push_back(static_cast<char>(value.r));
      raw.push_back(static_cast<char>(value.g));
      raw.push_back(static_cast<char>(value.b));
    }
  }
  std::string png("\x89PNG\r\n\x1a\n", 8);
  std::string header;
  put_be32(header, static_cast<std::uint32_t>(width_));
  put_be32(header, static_cast<std::uint32_t>(height_));
  header.push_back(8);  // bit depth
  header.push_back(2);  // colour type: truecolour RGB
  header.push_back(0);  // deflate
  header.push_back(0);  // adaptive filtering
  header.push_back(0);  // no interlace
  put_chunk(png, "IHDR", header);
  put_chunk(png, "IDAT", zlib_stored(raw));
  put_chunk(png, "IEND", std::string());
  file.write(png.data(), static_cast<std::streamsize>(png.size()));
  file.flush();
  if (!file) {
    if (error != nullptr) *error = "the image could not be written to the end";
    return false;
  }
  return true;
}

}  // namespace sculper::shell
