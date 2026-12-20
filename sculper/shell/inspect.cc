// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "inspect.h"

#include <algorithm>
#include <unordered_map>

namespace sculper::shell {
namespace {

/// ITU-R BT.601 luma, integer: the same weights the rasteriser's tests use for "is this pixel lit".
std::uint32_t luma_of(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
  return (299u * r + 587u * g + 114u * b + 500u) / 1000u;
}

/// The mean luma of one block of the rect. `rs` is the rect, `cell_*` the block inside it.
std::uint32_t block_mean_luma(const Surface& surface, const Rect& rect, std::int32_t x0,
                              std::int32_t x1, std::int32_t y0, std::int32_t y1,
                              std::uint64_t* pixels_out = nullptr) {
  const std::int32_t left = rect.x + x0;
  const std::int32_t right = rect.x + x1;
  const std::int32_t top = rect.y + y0;
  const std::int32_t bottom = rect.y + y1;
  std::uint64_t total = 0;
  std::uint64_t count = 0;
  for (std::int32_t y = top; y < bottom; ++y) {
    for (std::int32_t x = left; x < right; ++x) {
      const Rgba pixel = surface.pixel(x, y);
      total += luma_of(pixel.r, pixel.g, pixel.b);
      ++count;
    }
  }
  if (pixels_out != nullptr) *pixels_out = count;
  return count == 0 ? 0 : static_cast<std::uint32_t>(total / count);
}

char glyph_for(std::uint32_t luma) {
  const std::size_t last = kInspectRamp.size() - 1;
  const std::size_t index =
      static_cast<std::size_t>(static_cast<std::uint64_t>(luma) * last / 255u);
  return kInspectRamp[std::min(index, last)];
}

/// The grid edges of `count` cells over `length` pixels. Every cell has at least one pixel.
std::int32_t cell_edge(std::int32_t index, std::int32_t count, std::int32_t length) {
  return static_cast<std::int32_t>(static_cast<std::int64_t>(index) * length / count);
}

}  // namespace

bool inspect_surface(const Surface& surface, const InspectOptions& options, InspectReport* report,
                     std::string* error) {
  if (error != nullptr) error->clear();
  if (report == nullptr) return false;
  *report = InspectReport{};
  if (!surface.valid()) {
    if (error != nullptr) *error = "there is no surface to read yet";
    return false;
  }
  if (options.columns < kInspectMinColumns || options.columns > kInspectMaxColumns) {
    if (error != nullptr) {
      *error = "\"columns\" is between " + std::to_string(kInspectMinColumns) + " and " +
               std::to_string(kInspectMaxColumns);
    }
    return false;
  }
  if (options.rows < 0 || options.rows > kInspectMaxRows) {
    if (error != nullptr) {
      *error = "\"rows\" is 0 (from the aspect) or between 1 and " + std::to_string(kInspectMaxRows);
    }
    return false;
  }
  if (options.colours < 0 || options.colours > kInspectMaxColours) {
    if (error != nullptr) {
      *error = "\"colours\" is between 0 and " + std::to_string(kInspectMaxColours);
    }
    return false;
  }

  const Rect rect = options.rect.empty() ? surface.bounds() : intersect(options.rect, surface.bounds());
  if (rect.empty()) {
    if (error != nullptr) *error = "the region to read is empty or outside the surface";
    return false;
  }

  const std::int32_t columns = options.columns;
  // A character cell is about twice as tall as it is wide, so a square grid would squash the picture:
  // 1600x900 at 64 columns is 18 rows, which is the shape a reader recognises as a window.
  const std::int32_t rows =
      options.rows > 0
          ? options.rows
          : std::max<std::int32_t>(1, static_cast<std::int32_t>(
                                         (static_cast<std::int64_t>(columns) * rect.h + rect.w) /
                                         (static_cast<std::int64_t>(rect.w) * 2)));

  report->rect = rect;
  report->columns = columns;
  report->rows = rows;
  report->ramp = std::string(kInspectRamp);

  // One pass for the grid, the palette and the mean: they all read the same pixels, and a reading
  // that walks the frame three times is three times the work for the same answer.
  std::unordered_map<std::uint32_t, std::uint32_t> histogram;
  histogram.reserve(1024);
  std::uint64_t total_luma = 0;
  report->ascii.reserve(static_cast<std::size_t>(rows) * (static_cast<std::size_t>(columns) + 1));
  for (std::int32_t row = 0; row < rows; ++row) {
    const std::int32_t top = cell_edge(row, rows, rect.h);
    const std::int32_t bottom = cell_edge(row + 1, rows, rect.h);
    for (std::int32_t column = 0; column < columns; ++column) {
      const std::int32_t left = cell_edge(column, columns, rect.w);
      const std::int32_t right = cell_edge(column + 1, columns, rect.w);
      std::uint64_t cell_total = 0;
      std::uint64_t cell_count = 0;
      for (std::int32_t y = rect.y + top; y < rect.y + bottom; ++y) {
        for (std::int32_t x = rect.x + left; x < rect.x + right; ++x) {
          const Rgba pixel = surface.pixel(x, y);
          cell_total += luma_of(pixel.r, pixel.g, pixel.b);
          if (histogram.size() < kDistinctLimit) {
            const std::uint32_t key = (static_cast<std::uint32_t>(pixel.r) << 24) |
                                      (static_cast<std::uint32_t>(pixel.g) << 16) |
                                      (static_cast<std::uint32_t>(pixel.b) << 8) |
                                      static_cast<std::uint32_t>(pixel.a);
            ++histogram[key];
          } else {
            report->distinct_capped = true;
          }
          ++cell_count;
        }
      }
      total_luma += cell_total;
      const std::uint32_t mean =
          cell_count == 0 ? 0 : static_cast<std::uint32_t>(cell_total / cell_count);
      report->ascii.push_back(glyph_for(mean));
    }
    if (row + 1 < rows) report->ascii.push_back('\n');
  }

  report->pixels = static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h);
  report->mean_luma =
      report->pixels == 0
          ? 0
          : static_cast<std::uint32_t>(total_luma / static_cast<std::uint64_t>(report->pixels));

  // The palette: the most common colours and their share. Sorted by count and then by value, so two
  // runs of the same frame list them in the same order - an unordered_map's order is not an answer.
  report->distinct_colours = histogram.size();
  std::vector<std::pair<std::uint32_t, std::uint32_t>> ordered(histogram.begin(), histogram.end());
  std::sort(ordered.begin(), ordered.end(),
            [](const auto& a, const auto& b) {
              if (a.second != b.second) return a.second > b.second;
              return a.first < b.first;
            });
  const std::size_t wanted = std::min<std::size_t>(static_cast<std::size_t>(options.colours),
                                                  ordered.size());
  report->colours.reserve(wanted);
  for (std::size_t index = 0; index < wanted; ++index) {
    const std::uint32_t key = ordered[index].first;
    const std::uint64_t count = ordered[index].second;
    InspectColour entry;
    entry.colour = Rgba{static_cast<std::uint8_t>(key >> 24), static_cast<std::uint8_t>(key >> 16),
                        static_cast<std::uint8_t>(key >> 8), static_cast<std::uint8_t>(key)};
    entry.permille = report->pixels == 0
                         ? 0
                         : static_cast<std::uint32_t>(count * 1000u /
                                                      static_cast<std::uint64_t>(report->pixels));
    report->colours.push_back(entry);
  }

  // The hashes: 9x8 differences and an 8x8 average. Both from block means, both with the same
  // integer arithmetic as the grid above, so a reading is reproducible to the byte.
  std::uint32_t differences[9 * 8] = {};
  for (std::int32_t row = 0; row < 8; ++row) {
    for (std::int32_t column = 0; column < 9; ++column) {
      differences[row * 9 + column] =
          block_mean_luma(surface, rect, cell_edge(column, 9, rect.w),
                          cell_edge(column + 1, 9, rect.w), cell_edge(row, 8, rect.h),
                          cell_edge(row + 1, 8, rect.h));
    }
  }
  for (std::int32_t row = 0; row < 8; ++row) {
    for (std::int32_t column = 0; column < 8; ++column) {
      const std::uint32_t left = differences[row * 9 + column];
      const std::uint32_t right = differences[row * 9 + column + 1];
      if (left > right) report->dhash |= (1ull << ((row * 8) + column));
    }
  }

  std::uint32_t averages[8 * 8] = {};
  std::uint64_t average_sum = 0;
  for (std::int32_t row = 0; row < 8; ++row) {
    for (std::int32_t column = 0; column < 8; ++column) {
      averages[row * 8 + column] =
          block_mean_luma(surface, rect, cell_edge(column, 8, rect.w),
                          cell_edge(column + 1, 8, rect.w), cell_edge(row, 8, rect.h),
                          cell_edge(row + 1, 8, rect.h));
      average_sum += averages[row * 8 + column];
    }
  }
  const std::uint32_t average = static_cast<std::uint32_t>(average_sum / 64u);
  for (std::int32_t index = 0; index < 64; ++index) {
    if (averages[index] > average) report->ahash |= (1ull << index);
  }

  // The identity of what was read. The same recipe as `Surface::hash()` - the pixels, then the width
  // and the height - so a whole-surface reading carries the frame's own hash and a region's does not
  // pretend to be the frame's.
  std::uint64_t hash = 1469598103934665603ull;
  const auto feed = [&hash](std::uint64_t byte) {
    hash ^= byte & 0xFFull;
    hash *= 1099511628211ull;
  };
  for (std::int32_t y = rect.y; y < rect.bottom(); ++y) {
    for (std::int32_t x = rect.x; x < rect.right(); ++x) {
      const Rgba pixel = surface.pixel(x, y);
      feed(pixel.r);
      feed(pixel.g);
      feed(pixel.b);
      feed(pixel.a);
    }
  }
  for (int shift = 0; shift < 32; shift += 8) {
    feed(static_cast<std::uint64_t>(static_cast<std::uint32_t>(rect.w) >> shift));
    feed(static_cast<std::uint64_t>(static_cast<std::uint32_t>(rect.h) >> shift));
  }
  report->hash = hash;
  return true;
}

}  // namespace sculper::shell
