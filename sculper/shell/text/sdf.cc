// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The field itself: a two-pass Euclidean distance transform (Danielsson's 8-point sequential
// method) on two grids, one for the distance to the nearest inside pixel and one for the distance
// to the nearest outside pixel.
//
// Why two grids and not one signed pass: "distance to the nearest pixel of the other set" is only
// meaningful when the sets are separate. Inside pixels measure against outside pixels and vice
// versa, and the sign comes from which grid was read. A single grid with a signed seed treats the
// boundary as one set, which is what a flood fill gives, not what a distance gives.
//
// The transform measures centre to centre. The pixel centre next to a straight edge is exactly half
// a pixel from it, so subtracting half a pixel turns the discrete answer into the distance to the
// edge - exact along an edge, and within half a pixel near a corner where the nearest *centre* is
// not the nearest *point*.

#include "sdf.h"

#include <algorithm>
#include <cmath>

namespace sculper::shell::text {
namespace {

/// Larger than any distance inside a glyph-sized field, and small enough that a biased component
/// still fits in 16 bits. A grid cell that never found a seed keeps this.
constexpr std::int32_t kInf = 30000;
constexpr std::int32_t kOffset = 1 << 15;
static_assert(kInf + kOffset < 0x10000, "a biased component must fit in 16 bits");

/// A vector packed into one word: x in the high half, y in the low half, both biased by `kOffset`
/// so that negative components stay positive. One word per cell keeps the two grids cache-sized -
/// and the mask is what keeps a component that grew past the field from wrapping into the other.
std::uint32_t pack(std::int32_t dx, std::int32_t dy) {
  const auto x = static_cast<std::uint32_t>(dx + kOffset) & 0xFFFFu;
  const auto y = static_cast<std::uint32_t>(dy + kOffset) & 0xFFFFu;
  return (x << 16) | y;
}

std::int32_t unpack_x(std::uint32_t packed) {
  return static_cast<std::int32_t>(packed >> 16) - kOffset;
}

std::int32_t unpack_y(std::uint32_t packed) {
  return static_cast<std::int32_t>(packed & 0xFFFFu) - kOffset;
}

/// Row-major offset. One helper instead of a cast per index: `-Wconversion` in clang counts every
/// implicit `int` -> `size_t` in `y * stride + x` as a signedness change, and rightly so.
std::size_t offset(std::int32_t x, std::int32_t y, std::int32_t stride) {
  return static_cast<std::size_t>(y) * static_cast<std::size_t>(stride) +
         static_cast<std::size_t>(x);
}

std::int64_t squared(std::int32_t dx, std::int32_t dy) {
  const auto a = static_cast<std::int64_t>(dx);
  const auto b = static_cast<std::int64_t>(dy);
  return a * a + b * b;
}

/// One forward and one backward sweep over the grid: every cell adopts the neighbour vector that
/// points at the nearest seed. The two sweeps are enough because the offsets are at most 45 degrees
/// apart - the property the 8-point sequential transform relies on.
void propagate(std::uint32_t* grid, std::int32_t width, std::int32_t height) {
  const auto relax = [&](std::int32_t x, std::int32_t y, std::int32_t ox, std::int32_t oy) {
    const std::uint32_t other = grid[offset(x + ox, y + oy, width)];
    const std::int32_t dx = std::clamp(unpack_x(other) + ox, -kInf, kInf);
    const std::int32_t dy = std::clamp(unpack_y(other) + oy, -kInf, kInf);
    const std::uint32_t current = grid[offset(x, y, width)];
    if (squared(dx, dy) < squared(unpack_x(current), unpack_y(current))) {
      grid[offset(x, y, width)] = pack(dx, dy);
    }
  };

  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < width; ++x) {
      if (x > 0) relax(x, y, -1, 0);
      if (y > 0) {
        if (x > 0) relax(x, y, -1, -1);
        relax(x, y, 0, -1);
        if (x + 1 < width) relax(x, y, 1, -1);
      }
    }
  }
  for (std::int32_t y = height - 1; y >= 0; --y) {
    for (std::int32_t x = width - 1; x >= 0; --x) {
      if (x + 1 < width) relax(x, y, 1, 0);
      if (y + 1 < height) {
        if (x + 1 < width) relax(x, y, 1, 1);
        relax(x, y, 0, 1);
        if (x > 0) relax(x, y, -1, 1);
      }
    }
  }
}

}  // namespace

const char* error_name(SdfError error) {
  switch (error) {
    case SdfError::kNone: return "ok";
    case SdfError::kBadSize: return "the coverage or the page has no usable size";
    case SdfError::kBadParams: return "spread 0, or a border larger than the page";
    case SdfError::kNoScratch: return "the scratch grid is missing or too small";
    case SdfError::kOutOfPage: return "the field does not fit at that position";
  }
  return "unknown";
}

std::uint8_t sdf_encode(float distance, std::uint8_t spread) {
  if (spread == 0) return distance >= 0.0f ? 255 : 0;
  const float scale = 127.0f / static_cast<float>(spread);
  const long value = std::lround(static_cast<double>(kSdfEdge) +
                                 static_cast<double>(distance) * static_cast<double>(scale));
  return static_cast<std::uint8_t>(std::clamp<long>(value, 0, 255));
}

float sdf_decode(std::uint8_t value, std::uint8_t spread) {
  if (spread == 0) return value >= kSdfEdge ? 1.0f : -1.0f;
  return (static_cast<float>(value) - static_cast<float>(kSdfEdge)) *
         (static_cast<float>(spread) / 127.0f);
}

float sdf_coverage(std::uint8_t value, std::uint8_t spread, float px_range) {
  if (px_range <= 0.0f) return value >= kSdfEdge ? 1.0f : 0.0f;
  const float distance = sdf_decode(value, spread);
  // The edge is at 0 and positive distances are inside; the transition is one pixel wide by
  // default, centred on the edge, so a value that means "0.5 px outside" is half covered and one
  // that means "0.5 px inside" is also half covered - the pair sums to 1.
  return std::clamp(0.5f + distance / px_range, 0.0f, 1.0f);
}

SdfWrite sdf_write(const std::uint8_t* coverage, std::int32_t coverage_width,
                   std::int32_t coverage_height, std::int32_t coverage_stride,
                   const SdfTarget& page, std::int32_t page_x, std::int32_t page_y,
                   const SdfParams& params, std::uint32_t* scratch, std::size_t scratch_entries) {
  SdfWrite result;
  if (coverage == nullptr || coverage_width <= 0 || coverage_height <= 0 ||
      coverage_stride < coverage_width) {
    result.error = SdfError::kBadSize;
    return result;
  }
  if (!page.valid()) {
    result.error = SdfError::kBadSize;
    return result;
  }
  if (params.spread == 0) {
    result.error = SdfError::kBadParams;
    return result;
  }

  const std::int32_t field_w = sdf_field_width(coverage_width, params.border);
  const std::int32_t field_h = sdf_field_height(coverage_height, params.border);
  if (scratch == nullptr || scratch_entries < sdf_scratch_entries(coverage_width, coverage_height,
                                                                  params.border)) {
    result.error = SdfError::kNoScratch;
    return result;
  }
  const std::int32_t origin_x = page_x - static_cast<std::int32_t>(params.border);
  const std::int32_t origin_y = page_y - static_cast<std::int32_t>(params.border);
  if (origin_x < 0 || origin_y < 0 || origin_x + field_w > page.width ||
      origin_y + field_h > page.height) {
    result.error = SdfError::kOutOfPage;
    return result;
  }

  const std::size_t cells = static_cast<std::size_t>(field_w) * static_cast<std::size_t>(field_h);
  std::uint32_t* to_inside = scratch;          // nearest inside pixel, zero at every inside pixel
  std::uint32_t* to_outside = scratch + cells;  // nearest outside pixel, zero at every outside pixel

  const auto is_inside = [&](std::int32_t x, std::int32_t y) {
    const std::int32_t cx = x - static_cast<std::int32_t>(params.border);
    const std::int32_t cy = y - static_cast<std::int32_t>(params.border);
    if (cx < 0 || cy < 0 || cx >= coverage_width || cy >= coverage_height) return false;
    return coverage[offset(cx, cy, coverage_stride)] >= params.threshold;
  };

  for (std::int32_t y = 0; y < field_h; ++y) {
    for (std::int32_t x = 0; x < field_w; ++x) {
      const std::size_t index = offset(x, y, field_w);
      const bool inside = is_inside(x, y);
      to_inside[index] = inside ? pack(0, 0) : pack(kInf, 0);
      to_outside[index] = inside ? pack(kInf, 0) : pack(0, 0);
    }
  }
  propagate(to_inside, field_w, field_h);
  propagate(to_outside, field_w, field_h);

  for (std::int32_t y = 0; y < field_h; ++y) {
    for (std::int32_t x = 0; x < field_w; ++x) {
      const std::size_t index = offset(x, y, field_w);
      const bool inside = is_inside(x, y);
      // An inside pixel asks the *outside* grid how far away the nearest outside pixel is.
      const std::uint32_t seed = inside ? to_outside[index] : to_inside[index];
      const double centres = std::sqrt(static_cast<double>(squared(unpack_x(seed), unpack_y(seed))));
      // Centre to centre, minus the half pixel between a centre and the edge it faces.
      const float distance = static_cast<float>(centres) - 0.5f;
      const std::uint8_t value =
          sdf_encode(inside ? distance : -distance, params.spread);
      page.pixels[offset(origin_x + x, origin_y + y, page.stride)] = value;
    }
  }

  result.field_width = field_w;
  result.field_height = field_h;
  result.written = static_cast<std::uint32_t>(cells);
  return result;
}

std::uint8_t sdf_sample(const SdfTarget& page, float x, float y) {
  if (!page.valid()) return 0;
  const float max_x = static_cast<float>(page.width - 1);
  const float max_y = static_cast<float>(page.height - 1);
  const float px = std::clamp(x - 0.5f, 0.0f, max_x);
  const float py = std::clamp(y - 0.5f, 0.0f, max_y);
  const auto x0 = static_cast<std::int32_t>(px);
  const auto y0 = static_cast<std::int32_t>(py);
  const std::int32_t x1 = std::min(x0 + 1, page.width - 1);
  const std::int32_t y1 = std::min(y0 + 1, page.height - 1);
  const float tx = px - static_cast<float>(x0);
  const float ty = py - static_cast<float>(y0);
  const auto at = [&](std::int32_t cx, std::int32_t cy) {
    return static_cast<float>(page.pixels[offset(cx, cy, page.stride)]);
  };
  const float top = at(x0, y0) * (1.0f - tx) + at(x1, y0) * tx;
  const float bottom = at(x0, y1) * (1.0f - tx) + at(x1, y1) * tx;
  const long value = std::lround(static_cast<double>(top * (1.0f - ty) + bottom * ty));
  return static_cast<std::uint8_t>(std::clamp<long>(value, 0, 255));
}

bool sdf_inside(const SdfTarget& page, float x, float y) {
  return sdf_sample(page, x, y) >= kSdfEdge;
}

}  // namespace sculper::shell::text
