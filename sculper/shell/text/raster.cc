// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The four steps from a font file to a coverage bitmap. The header states the contract; the
// comments here are about the places where a TrueType reader goes wrong without telling anyone:
// a segment searched in the wrong order, a delta read with the wrong sign, a contour that starts
// on an off-curve point, and a scanline filled twice.

#include "raster.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sculper::shell::text {
namespace {

// ---------------------------------------------------------------------------------------------
// Big-endian readers. SFNT is big-endian throughout; reading an `std::int16_t` through a cast
// would be a strict-aliasing violation and a byte-order bug on a big-endian target at once.
// ---------------------------------------------------------------------------------------------

std::uint16_t be16(const std::uint8_t* p) {
  return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) |
                                    static_cast<std::uint16_t>(p[1]));
}

std::int16_t bes16(const std::uint8_t* p) { return static_cast<std::int16_t>(be16(p)); }

std::uint32_t be32(const std::uint8_t* p) {
  return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
         (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
}

std::int16_t f2dot14(const std::uint8_t* p) {
  return static_cast<std::int16_t>(be16(p));
}

/// `offset .. offset + length` lies inside a buffer of `size` bytes.
bool inside(std::size_t offset, std::size_t length, std::size_t size) {
  return offset <= size && length <= size - offset;
}

bool tag_is(const std::uint8_t* p, const char* tag) {
  return p[0] == static_cast<std::uint8_t>(tag[0]) && p[1] == static_cast<std::uint8_t>(tag[1]) &&
         p[2] == static_cast<std::uint8_t>(tag[2]) && p[3] == static_cast<std::uint8_t>(tag[3]);
}

// ---------------------------------------------------------------------------------------------
// cmap
// ---------------------------------------------------------------------------------------------

/// Score for a `cmap` subtable: full Unicode beats BMP-only beats vendor encodings, and a format
/// this file cannot read scores -1.
int subtable_score(std::uint16_t platform, std::uint16_t encoding, std::uint16_t format) {
  if (format != 4 && format != 12) return -1;
  if (platform == 3 && encoding == 10) return 6;  // Windows UCS-4
  if (platform == 0 && format == 12) return 5;    // Unicode, full repertoire
  if (platform == 3 && encoding == 1) return 4;   // Windows BMP
  if (platform == 0) return 3;                    // Unicode BMP
  return -1;
}

std::uint16_t lookup_format4(const std::uint8_t* sub, std::uint32_t length, std::uint32_t codepoint) {
  if (length < 16 || codepoint > 0xFFFF) return 0;
  const std::uint16_t segments = be16(sub + 6) / 2;
  if (segments == 0) return 0;
  if (16 + static_cast<std::size_t>(segments) * 8 > length) return 0;

  const std::uint8_t* end_codes = sub + 14;
  const std::uint8_t* start_codes = end_codes + segments * 2 + 2;
  const std::uint8_t* deltas = start_codes + segments * 2;
  const std::uint8_t* range_offsets = deltas + segments * 2;
  const std::uint16_t c = static_cast<std::uint16_t>(codepoint);

  for (std::uint16_t index = 0; index < segments; ++index) {
    if (be16(end_codes + index * 2) < c) continue;  // segments are sorted; the first hit wins
    const std::uint16_t start = be16(start_codes + index * 2);
    if (start > c) return 0;  // in the gap between two segments: unmapped
    const std::int16_t delta = bes16(deltas + index * 2);
    const std::uint16_t range = be16(range_offsets + index * 2);
    if (range == 0) return static_cast<std::uint16_t>(c + delta);

    // idRangeOffset is relative to *its own address* - the one part of format 4 that everyone
    // gets wrong once, because every other offset in the format is relative to the subtable.
    const std::size_t address = static_cast<std::size_t>(range_offsets + index * 2 - sub) + range +
                                static_cast<std::size_t>(c - start) * 2;
    if (!inside(address, 2, length)) return 0;
    const std::uint16_t glyph = be16(sub + address);
    if (glyph == 0) return 0;
    return static_cast<std::uint16_t>(glyph + delta);
  }
  return 0;
}

std::uint16_t lookup_format12(const std::uint8_t* sub, std::uint32_t length, std::uint32_t codepoint) {
  if (length < 16) return 0;
  const std::uint32_t groups = be32(sub + 12);
  if (groups > (length - 16) / 12) return 0;
  for (std::uint32_t index = 0; index < groups; ++index) {
    const std::uint8_t* group = sub + 16 + index * 12;
    const std::uint32_t start = be32(group);
    const std::uint32_t end = be32(group + 4);
    if (codepoint < start || codepoint > end) continue;
    return static_cast<std::uint16_t>(be32(group + 8) + (codepoint - start));
  }
  return 0;
}

// ---------------------------------------------------------------------------------------------
// glyf
// ---------------------------------------------------------------------------------------------

struct GlyphSlot {
  std::uint32_t start = 0;
  std::uint32_t end = 0;
  bool ok = false;
};

GlyphSlot glyph_slot(const std::uint8_t* data, std::size_t size, const SfntTables& tables,
                     std::uint16_t glyph) {
  GlyphSlot slot;
  const std::size_t entry = tables.short_loca ? 2 : 4;
  if (!inside(tables.loca + static_cast<std::size_t>(glyph) * entry, entry * 2, size)) return slot;
  const auto read = [&](std::uint16_t index) -> std::uint32_t {
    const std::size_t offset = tables.loca + static_cast<std::size_t>(index) * entry;
    return tables.short_loca ? be16(data + offset) * 2u : be32(data + offset);
  };
  slot.start = read(glyph);
  slot.end = read(static_cast<std::uint16_t>(glyph + 1));
  slot.ok = slot.end >= slot.start && inside(tables.glyf + slot.start, slot.end - slot.start, size);
  return slot;
}

RasterError decode_glyph(const std::uint8_t* data, std::size_t size, const SfntTables& tables,
                         std::uint16_t glyph, Outline& outline, std::uint8_t depth);

/// Simple glyph: contour end points, then a repeat-encoded flag array, then the deltas.
RasterError decode_simple(const std::uint8_t* glyph, std::size_t length, std::uint16_t contours,
                          Outline& outline) {
  if (length < 10u + static_cast<std::size_t>(contours) * 2u) return RasterError::kTruncated;

  std::uint16_t ends[kMaxContours];
  std::uint32_t points = 0;
  for (std::uint16_t index = 0; index < contours; ++index) {
    const std::uint16_t end = be16(glyph + 10 + index * 2);
    if (index > 0 && end <= ends[index - 1]) return RasterError::kTruncated;  // not monotone
    ends[index] = end;
    points = static_cast<std::uint32_t>(end) + 1;
  }
  if (points > kMaxOutlinePoints) return RasterError::kTooManyPoints;

  const std::uint16_t base_point = outline.point_count;
  const std::uint16_t base_contour = outline.contour_count;
  if (points + base_point > outline.point_capacity ||
      contours + base_contour > outline.contour_capacity) {
    return RasterError::kTooManyPoints;
  }

  // Instructions are bytecode for the hinting machine; they are skipped, not executed (see the
  // header). Skipping them is only safe because their length is read and jumped over.
  const std::uint8_t* p = glyph + 10 + contours * 2;
  const std::size_t header = static_cast<std::size_t>(p - glyph);
  if (length < header + 2) return RasterError::kTruncated;
  const std::uint16_t instructions = be16(p);
  p += 2;
  if (length < header + 2 + instructions) return RasterError::kTruncated;
  p += instructions;

  std::uint8_t flags[kMaxOutlinePoints]{};
  std::uint32_t at = 0;
  while (at < points) {
    if (static_cast<std::size_t>(p - glyph) >= length) return RasterError::kTruncated;
    const std::uint8_t flag = *p++;
    flags[at++] = flag;
    if ((flag & 0x08) != 0) {  // REPEAT: the next byte says how many more points carry this flag
      if (static_cast<std::size_t>(p - glyph) >= length) return RasterError::kTruncated;
      std::uint8_t repeat = *p++;
      while (repeat > 0 && at < points) {
        flags[at++] = flag;
        --repeat;
      }
    }
  }

  // x deltas, then y deltas. A short delta carries its sign in the flag bit, which is why the
  // bit means "positive" instead of "same" only when the short bit is set.
  std::int32_t x = 0;
  for (std::uint32_t index = 0; index < points; ++index) {
    const std::uint8_t flag = flags[index];
    if ((flag & 0x02) != 0) {
      if (static_cast<std::size_t>(p - glyph) >= length) return RasterError::kTruncated;
      const auto delta = static_cast<std::int32_t>(*p++);
      x += (flag & 0x10) != 0 ? delta : -delta;
    } else if ((flag & 0x10) == 0) {
      if (length < static_cast<std::size_t>(p - glyph) + 2) return RasterError::kTruncated;
      x += bes16(p);
      p += 2;
    }
    OutlinePoint& point = outline.points[base_point + index];
    point.x = static_cast<float>(x);
    point.on_curve = (flag & 0x01) != 0;
  }

  std::int32_t y = 0;
  for (std::uint32_t index = 0; index < points; ++index) {
    const std::uint8_t flag = flags[index];
    if ((flag & 0x04) != 0) {
      if (static_cast<std::size_t>(p - glyph) >= length) return RasterError::kTruncated;
      const auto delta = static_cast<std::int32_t>(*p++);
      y += (flag & 0x20) != 0 ? delta : -delta;
    } else if ((flag & 0x20) == 0) {
      if (length < static_cast<std::size_t>(p - glyph) + 2) return RasterError::kTruncated;
      y += bes16(p);
      p += 2;
    }
    outline.points[base_point + index].y = static_cast<float>(y);
  }

  // The contour end points in the file are relative to this glyph, which is not where the points
  // end up when the glyph is a component of a composite: every index is shifted by the base. A
  // reader that forgets this gets a correct first component and empty ones behind it.
  std::uint16_t first = base_point;
  for (std::uint16_t index = 0; index < contours; ++index) {
    const std::uint16_t end = static_cast<std::uint16_t>(base_point + ends[index]);
    outline.contours[base_contour + index].first = first;
    outline.contours[base_contour + index].count = static_cast<std::uint16_t>(end - first + 1u);
    first = static_cast<std::uint16_t>(end + 1u);
  }
  outline.point_count = static_cast<std::uint16_t>(base_point + points);
  outline.contour_count = static_cast<std::uint16_t>(base_contour + contours);
  return RasterError::kNone;
}

/// Composite glyph: a sequence of component records, each a glyph index plus an affine transform.
///
/// The component is decoded *into the same outline* and then transformed in place, which is why
/// this needs no second buffer and cannot overflow the stack by recursing with a copy per level.
RasterError decode_composite(const std::uint8_t* data, std::size_t size, const SfntTables& tables,
                             const std::uint8_t* glyph, std::size_t length, Outline& outline,
                             std::uint8_t depth) {
  if (depth >= kMaxCompositeDepth) return RasterError::kUnsupportedComposite;

  std::size_t p = 10;
  bool more = true;
  while (more) {
    if (length < p + 4) return RasterError::kTruncated;
    const std::uint16_t flags = be16(glyph + p);
    const std::uint16_t component = be16(glyph + p + 2);
    p += 4;

    if ((flags & 0x0002) == 0) return RasterError::kUnsupportedComposite;  // point matching

    std::int32_t dx = 0;
    std::int32_t dy = 0;
    if ((flags & 0x0001) != 0) {  // ARG_1_AND_2_ARE_WORDS
      if (length < p + 4) return RasterError::kTruncated;
      dx = bes16(glyph + p);
      dy = bes16(glyph + p + 2);
      p += 4;
    } else {
      if (length < p + 2) return RasterError::kTruncated;
      dx = static_cast<std::int8_t>(glyph[p]);
      dy = static_cast<std::int8_t>(glyph[p + 1]);
      p += 2;
    }

    float a = 1.0f;
    float b = 0.0f;
    float c = 0.0f;
    float d = 1.0f;
    const auto read_scale = [&](float& value) -> bool {
      if (length < p + 2) return false;
      value = static_cast<float>(f2dot14(glyph + p)) / 16384.0f;
      p += 2;
      return true;
    };
    if ((flags & 0x0008) != 0) {  // one scale for both axes
      float scale = 1.0f;
      if (!read_scale(scale)) return RasterError::kTruncated;
      a = scale;
      d = scale;
    } else if ((flags & 0x0040) != 0) {  // separate x and y scale
      if (!read_scale(a) || !read_scale(d)) return RasterError::kTruncated;
    } else if ((flags & 0x0080) != 0) {  // full 2x2
      if (!read_scale(a) || !read_scale(b) || !read_scale(c) || !read_scale(d)) {
        return RasterError::kTruncated;
      }
    }

    const std::uint16_t first_new = outline.point_count;
    const RasterError error = decode_glyph(data, size, tables, component, outline,
                                           static_cast<std::uint8_t>(depth + 1));
    if (error != RasterError::kNone && error != RasterError::kEmptyGlyph) return error;
    for (std::uint16_t index = first_new; index < outline.point_count; ++index) {
      const float px = outline.points[index].x;
      const float py = outline.points[index].y;
      outline.points[index].x = a * px + c * py + static_cast<float>(dx);
      outline.points[index].y = b * px + d * py + static_cast<float>(dy);
    }
    more = (flags & 0x0020) != 0;
  }
  return outline.point_count == 0 ? RasterError::kEmptyGlyph : RasterError::kNone;
}

RasterError decode_glyph(const std::uint8_t* data, std::size_t size, const SfntTables& tables,
                         std::uint16_t glyph, Outline& outline, std::uint8_t depth) {
  if (glyph >= tables.glyphs) return RasterError::kNoGlyph;
  const GlyphSlot slot = glyph_slot(data, size, tables, glyph);
  if (!slot.ok) return RasterError::kTruncated;
  if (slot.start == slot.end) return RasterError::kEmptyGlyph;  // loca says "no outline"

  const std::uint8_t* glyph_data = data + tables.glyf + slot.start;
  const std::size_t length = slot.end - slot.start;
  if (length < 10) return RasterError::kTruncated;
  const std::int16_t contours = bes16(glyph_data);
  if (contours == 0) return RasterError::kEmptyGlyph;
  if (contours < 0) return decode_composite(data, size, tables, glyph_data, length, outline, depth);
  if (static_cast<std::uint32_t>(contours) > kMaxContours) return RasterError::kTooManyPoints;
  return decode_simple(glyph_data, length, static_cast<std::uint16_t>(contours), outline);
}

// ---------------------------------------------------------------------------------------------
// Flatten
// ---------------------------------------------------------------------------------------------

/// Appends points, remembering whether the storage ran out.
class PathWriter {
 public:
  PathWriter(PathPoint* out, std::uint32_t capacity) : out_(out), capacity_(capacity) {}

  void put(float x, float y) {
    if (count_ >= capacity_) {
      truncated_ = true;
      return;
    }
    out_[count_++] = PathPoint{x, y, false};
  }

  void end_contour(std::uint32_t first) {
    if (!truncated_ && count_ > first) out_[count_ - 1].end = true;
  }

  std::uint32_t count() const { return count_; }
  bool truncated() const { return truncated_; }

 private:
  PathPoint* out_;
  std::uint32_t capacity_;
  std::uint32_t count_ = 0;
  bool truncated_ = false;
};

/// One quadratic segment, subdivided so that the curve deviates less than `tolerance` pixels from
/// the polyline. The maximum deviation of a quadratic from its chord is |2c - p0 - p1| / 4, and
/// subdividing into n pieces divides the error by n² - hence n = sqrt(deviation / tolerance).
void emit_quadratic(PathWriter& writer, float x0, float y0, float cx, float cy, float x1,
                    float y1, float tolerance) {
  const float deviation =
      std::sqrt((2.0f * cx - x0 - x1) * (2.0f * cx - x0 - x1) +
                (2.0f * cy - y0 - y1) * (2.0f * cy - y0 - y1)) *
      0.25f;
  std::int32_t steps = 1;
  if (tolerance > 0.0f && deviation > tolerance) {
    steps = static_cast<std::int32_t>(std::ceil(std::sqrt(deviation / tolerance)));
    steps = std::clamp(steps, 1, 32);
  }
  for (std::int32_t step = 1; step <= steps; ++step) {
    const float t = static_cast<float>(step) / static_cast<float>(steps);
    const float u = 1.0f - t;
    writer.put(u * u * x0 + 2.0f * u * t * cx + t * t * x1,
               u * u * y0 + 2.0f * u * t * cy + t * t * y1);
  }
}

void flatten_contour(const Outline& outline, const OutlineContour& contour, float scale, float dx,
                     float dy, float tolerance, PathWriter& writer) {
  const std::uint16_t count = contour.count;
  const OutlinePoint* points = outline.points + contour.first;
  if (count == 0) return;

  // A contour may start on an off-curve point. If *every* point is off-curve the start is the
  // midpoint of the last and the first point - the case a font with a circle drawn as four
  // control points hits, and the case a naive reader loses one quarter of.
  std::uint16_t start = count;
  for (std::uint16_t index = 0; index < count; ++index) {
    if (points[index].on_curve) {
      start = index;
      break;
    }
  }

  float cur_x = 0.0f;
  float cur_y = 0.0f;
  bool control = false;
  float control_x = 0.0f;
  float control_y = 0.0f;

  if (start == count) {
    // Every point is a control point: the pen starts on the implied midpoint between the last and
    // the first, and the first control point is already pending.
    cur_x = (points[count - 1].x + points[0].x) * 0.5f;
    cur_y = (points[count - 1].y + points[0].y) * 0.5f;
    control = true;
    control_x = points[0].x;
    control_y = points[0].y;
  } else {
    cur_x = points[start].x;
    cur_y = points[start].y;
  }

  const float start_x = cur_x * scale + dx;
  const float start_y = -cur_y * scale + dy;  // font units are y-up, pixels are y-down
  const std::uint32_t first_written = writer.count();
  writer.put(start_x, start_y);

  const auto to_pixel = [&](const OutlinePoint& point, float& out_x, float& out_y) {
    out_x = point.x * scale + dx;
    out_y = -point.y * scale + dy;
  };

  // Walk the points *after* the start and stop before wrapping onto it: the closing segment back
  // to the start is emitted once, at the end, whether or not a control point is pending.
  const std::uint16_t begin = static_cast<std::uint16_t>(start == count ? 1 : (start + 1) % count);
  const std::uint32_t steps = static_cast<std::uint32_t>(count) - 1;
  for (std::uint32_t step = 0; step < steps; ++step) {
    const std::uint16_t index = static_cast<std::uint16_t>((begin + step) % count);
    const OutlinePoint& point = points[index];
    float px = 0.0f;
    float py = 0.0f;
    to_pixel(point, px, py);
    if (point.on_curve) {
      if (control) {
        float cx = 0.0f;
        float cy = 0.0f;
        to_pixel(OutlinePoint{control_x, control_y, false}, cx, cy);
        emit_quadratic(writer, cur_x * scale + dx, -cur_y * scale + dy, cx, cy, px, py, tolerance);
        control = false;
      } else {
        writer.put(px, py);
      }
      cur_x = point.x;
      cur_y = point.y;
    } else if (control) {
      // Two off-curve points in a row: the point between them is on the curve, implied.
      const float mx = (control_x + point.x) * 0.5f;
      const float my = (control_y + point.y) * 0.5f;
      float cx = 0.0f;
      float cy = 0.0f;
      to_pixel(OutlinePoint{control_x, control_y, false}, cx, cy);
      emit_quadratic(writer, cur_x * scale + dx, -cur_y * scale + dy, cx, cy, mx * scale + dx,
                     -my * scale + dy, tolerance);
      cur_x = mx;
      cur_y = my;
      control_x = point.x;
      control_y = point.y;
    } else {
      control = true;
      control_x = point.x;
      control_y = point.y;
    }
    if (writer.truncated()) return;
  }

  // Close the contour back to its start point.
  if (control) {
    float cx = 0.0f;
    float cy = 0.0f;
    to_pixel(OutlinePoint{control_x, control_y, false}, cx, cy);
    emit_quadratic(writer, cur_x * scale + dx, -cur_y * scale + dy, cx, cy, start_x, start_y,
                   tolerance);
  }
  writer.end_contour(first_written);
}

// ---------------------------------------------------------------------------------------------
// Scanline fill
// ---------------------------------------------------------------------------------------------

/// Adds the horizontal span [xa, xb) with full weight into the row accumulators, splitting it at
/// pixel boundaries so the horizontal coverage is exact instead of sampled.
void add_span(std::uint32_t* row, std::int32_t width, float xa, float xb, std::uint32_t weight) {
  xa = std::max(xa, 0.0f);
  xb = std::min(xb, static_cast<float>(width));
  if (xb <= xa) return;

  const auto add = [&](std::int32_t index, float fraction) {
    if (index < 0 || index >= width) return;
    const auto value = static_cast<std::uint32_t>(std::lround(fraction * static_cast<float>(weight)));
    row[index] += value;
  };

  const auto first = static_cast<std::int32_t>(std::floor(xa));
  const auto last = static_cast<std::int32_t>(std::floor(xb));
  if (first == last) {
    add(first, xb - xa);
    return;
  }
  add(first, static_cast<float>(first + 1) - xa);
  for (std::int32_t index = first + 1; index < last; ++index) add(index, 1.0f);
  add(last, xb - static_cast<float>(last));
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// Public
// ---------------------------------------------------------------------------------------------

const char* error_name(RasterError error) {
  switch (error) {
    case RasterError::kNone: return "ok";
    case RasterError::kNoDirectory: return "not an SFNT file";
    case RasterError::kMissingTable: return "a required table is missing";
    case RasterError::kTruncated: return "a table points past the end of the file";
    case RasterError::kNoGlyph: return "no such glyph";
    case RasterError::kEmptyGlyph: return "the glyph has no outline";
    case RasterError::kTooManyPoints: return "the outline exceeds the storage";
    case RasterError::kUnsupportedComposite: return "unsupported composite glyph";
    case RasterError::kCffOutlines: return "OpenType-CFF outlines are not supported";
    case RasterError::kTooManyCrossings: return "a scanline crosses too many edges";
    case RasterError::kNoScratch: return "the coverage buffer is missing or too narrow";
  }
  return "unknown";
}

SfntTables parse_sfnt(const std::uint8_t* data, std::size_t size) {
  SfntTables tables;
  if (data == nullptr || size < 12) {
    tables.error = RasterError::kNoDirectory;
    return tables;
  }
  const std::uint32_t version = be32(data);
  if (version == 0x4F54544Fu) {  // 'OTTO': CFF outlines, refused by name
    tables.error = RasterError::kCffOutlines;
    return tables;
  }
  if (version != 0x00010000u && version != 0x74727565u) {  // 1.0 or 'true'
    tables.error = RasterError::kNoDirectory;
    return tables;
  }

  const std::uint16_t count = be16(data + 4);
  if (!inside(12, static_cast<std::size_t>(count) * 16, size)) {
    tables.error = RasterError::kNoDirectory;
    return tables;
  }

  struct Wanted {
    const char* tag;
    std::uint32_t* offset;
    std::uint32_t* length;
  };
  const Wanted wanted[] = {
      {"head", &tables.head, nullptr}, {"maxp", &tables.maxp, nullptr},
      {"hhea", &tables.hhea, nullptr}, {"hmtx", &tables.hmtx, &tables.hmtx_length},
      {"cmap", &tables.cmap, &tables.cmap_length},
      {"loca", &tables.loca, &tables.loca_length},
      {"glyf", &tables.glyf, &tables.glyf_length},
  };
  constexpr std::size_t kWanted = sizeof(wanted) / sizeof(wanted[0]);
  std::uint32_t lengths[kWanted]{};

  for (std::uint16_t index = 0; index < count; ++index) {
    const std::uint8_t* record = data + 12 + index * 16;
    const std::uint32_t offset = be32(record + 8);
    const std::uint32_t length = be32(record + 12);
    for (std::size_t slot = 0; slot < kWanted; ++slot) {
      if (!tag_is(record, wanted[slot].tag)) continue;
      if (!inside(offset, length, size)) {
        tables.error = RasterError::kTruncated;
        return tables;
      }
      *wanted[slot].offset = offset;
      lengths[slot] = length;
    }
  }

  for (std::size_t slot = 0; slot < kWanted; ++slot) {
    if (*wanted[slot].offset == 0) {
      tables.error = RasterError::kMissingTable;
      return tables;
    }
    if (wanted[slot].length != nullptr) *wanted[slot].length = lengths[slot];
  }

  if (lengths[0] < 54 || lengths[1] < 6 || lengths[2] < 36) {
    tables.error = RasterError::kTruncated;
    return tables;
  }

  tables.units_per_em = be16(data + tables.head + 18);
  tables.short_loca = bes16(data + tables.head + 50) == 0;
  tables.x_min = be16(data + tables.head + 36);
  tables.y_min = be16(data + tables.head + 38);
  tables.x_max = be16(data + tables.head + 40);
  tables.y_max = be16(data + tables.head + 42);

  tables.glyphs = be16(data + tables.maxp + 4);
  tables.ascent = bes16(data + tables.hhea + 4);
  tables.descent = static_cast<std::int16_t>(-bes16(data + tables.hhea + 6));
  tables.line_gap = bes16(data + tables.hhea + 8);
  tables.metrics = be16(data + tables.hhea + 34);

  // A font that claims zero glyphs or a nonsensical em is broken; every division below (scale,
  // line height, advance) would inherit the nonsense.
  if (tables.glyphs == 0 || tables.units_per_em < 16 || tables.units_per_em > 16384 ||
      tables.metrics == 0 || tables.metrics > tables.glyphs) {
    tables.error = RasterError::kNoDirectory;
    return tables;
  }
  if (tables.loca_length < static_cast<std::uint32_t>(tables.glyphs + 1) * (tables.short_loca ? 2 : 4)) {
    tables.error = RasterError::kTruncated;
    return tables;
  }

  tables.ok = true;
  return tables;
}

std::uint16_t glyph_index(const std::uint8_t* data, std::size_t size, const SfntTables& tables,
                          std::uint32_t codepoint) {
  if (!tables.ok || data == nullptr) return 0;
  if (!inside(tables.cmap, tables.cmap_length, size) || tables.cmap_length < 4) return 0;
  const std::uint8_t* cmap = data + tables.cmap;
  const std::uint16_t subtables = be16(cmap + 2);
  if (!inside(4, static_cast<std::size_t>(subtables) * 8, tables.cmap_length)) return 0;

  std::uint32_t best = 0;
  std::uint32_t best_length = 0;
  int best_score = -1;
  std::uint16_t best_format = 0;
  for (std::uint16_t index = 0; index < subtables; ++index) {
    const std::uint8_t* record = cmap + 4 + index * 8;
    const std::uint32_t offset = be32(record + 4);
    if (!inside(offset, 4, tables.cmap_length)) continue;
    const std::uint16_t format = be16(cmap + offset);
    const int score = subtable_score(be16(record), be16(record + 2), format);
    if (score <= best_score) continue;
    best = offset;
    best_length = format == 12 ? be32(cmap + offset + 4) : be16(cmap + offset + 2);
    if (!inside(best, best_length, tables.cmap_length)) continue;
    best_score = score;
    best_format = format;
  }
  if (best_score < 0) return 0;
  return best_format == 12 ? lookup_format12(cmap + best, best_length, codepoint)
                           : lookup_format4(cmap + best, best_length, codepoint);
}

std::uint16_t advance_width(const std::uint8_t* data, std::size_t size, const SfntTables& tables,
                            std::uint16_t glyph) {
  if (!tables.ok || data == nullptr || glyph >= tables.glyphs) return 0;
  if (!inside(tables.hmtx, tables.hmtx_length, size)) return 0;
  // Glyphs past numberOfHMetrics share the last advance (monospaced tails are stored that way).
  const std::uint16_t index = std::min<std::uint16_t>(glyph, static_cast<std::uint16_t>(tables.metrics - 1));
  const std::size_t offset = static_cast<std::size_t>(index) * 4;
  if (!inside(offset, 2, tables.hmtx_length)) return 0;
  return be16(data + tables.hmtx + offset);
}

RasterError glyph_outline(const std::uint8_t* data, std::size_t size, const SfntTables& tables,
                          std::uint16_t glyph, Outline& outline) {
  outline.point_count = 0;
  outline.contour_count = 0;
  if (!tables.ok || data == nullptr || outline.points == nullptr || outline.contours == nullptr) {
    return tables.error == RasterError::kNone ? RasterError::kTruncated : tables.error;
  }
  return decode_glyph(data, size, tables, glyph, outline, 0);
}

FlattenResult flatten(const Outline& outline, float scale, float dx, float dy, float tolerance,
                      PathPoint* out, std::uint32_t capacity) {
  FlattenResult result;
  if (outline.points == nullptr || outline.contours == nullptr || out == nullptr) return result;
  PathWriter writer(out, capacity);
  for (std::uint16_t index = 0; index < outline.contour_count; ++index) {
    const OutlineContour& contour = outline.contours[index];
    if (contour.count < 2 || static_cast<std::uint32_t>(contour.first) + contour.count >
                                 outline.point_count) {
      continue;
    }
    flatten_contour(outline, contour, scale, dx, dy, tolerance, writer);
    if (writer.truncated()) break;
  }
  result.points = writer.count();
  result.truncated = writer.truncated();
  for (std::uint32_t index = 0; index < writer.count(); ++index) {
    if (out[index].end) ++result.contours;
  }
  return result;
}

RasterResult rasterize(const PathPoint* path, std::uint32_t count, std::uint8_t* pixels,
                       std::uint16_t width, std::uint16_t height, std::uint16_t stride,
                       std::uint8_t samples, std::uint32_t* scratch, std::uint32_t scratch_capacity) {
  RasterResult result;
  if (pixels == nullptr || width == 0 || height == 0 || stride < width) return result;

  // The bitmap is cleared even when there is nothing to draw: an accumulator that keeps last
  // frame's coverage is a ghost that only appears under a still camera.
  for (std::uint16_t row = 0; row < height; ++row) {
    std::memset(pixels + static_cast<std::size_t>(row) * stride, 0, width);
  }
  if (path == nullptr || count < 3) return result;
  if (scratch == nullptr || scratch_capacity < width) {
    result.error = RasterError::kNoScratch;
    return result;
  }

  const std::uint8_t levels = std::clamp<std::uint8_t>(samples, 1, 16);
  // One sub-scanline contributes 1/levels of a pixel; in Q16 the full pixel is 65536, so the
  // rounding error per pixel is at most `levels` units of 65536 - a tenth of a coverage step.
  const auto weight = static_cast<std::uint32_t>(65536 / levels);

  float min_y = path[0].y;
  float max_y = path[0].y;
  for (std::uint32_t index = 1; index < count; ++index) {
    min_y = std::min(min_y, path[index].y);
    max_y = std::max(max_y, path[index].y);
  }
  const auto row_begin = std::max<std::int32_t>(
      0, static_cast<std::int32_t>(std::floor(min_y)));
  const auto row_end =
      std::min<std::int32_t>(height, static_cast<std::int32_t>(std::ceil(max_y)));
  if (row_begin >= row_end) return result;

  float crossings[kMaxCrossings];
  std::int8_t directions[kMaxCrossings];
  std::uint64_t total_q16 = 0;

  for (std::int32_t row = row_begin; row < row_end; ++row) {
    std::memset(scratch, 0, sizeof(std::uint32_t) * width);
    std::uint16_t most_crossings = 0;

    for (std::uint8_t level = 0; level < levels; ++level) {
      const float y = static_cast<float>(row) + (static_cast<float>(level) + 0.5f) /
                                                   static_cast<float>(levels);
      std::uint16_t used = 0;
      std::uint32_t contour_start = 0;
      bool overflow = false;

      for (std::uint32_t index = 0; index < count; ++index) {
        const PathPoint& from = path[index];
        // The last point closes its contour whether or not the caller remembered the flag: reading
        // `path[count]` because a marker is missing is the kind of bug the sanitizer finds and a
        // release build hides.
        const bool closes = from.end || index + 1 == count;
        const std::uint32_t next = closes ? contour_start : index + 1;
        const PathPoint& to = path[next];
        if (from.end) contour_start = index + 1;
        if (next == index || from.y == to.y) continue;  // degenerate or horizontal
        const float low = std::min(from.y, to.y);
        const float high = std::max(from.y, to.y);
        if (y < low || y >= high) continue;
        if (used >= kMaxCrossings) {
          overflow = true;
          break;
        }
        const float t = (y - from.y) / (to.y - from.y);
        crossings[used] = from.x + t * (to.x - from.x);
        directions[used] = to.y > from.y ? 1 : -1;
        ++used;
      }
      if (overflow) {
        result.error = RasterError::kTooManyCrossings;
        return result;
      }
      most_crossings = std::max(most_crossings, used);

      // Insertion sort: a glyph has a handful of crossings per scanline, and the sort is stable
      // in a way that keeps the output byte-identical across platforms.
      for (std::uint16_t index = 1; index < used; ++index) {
        const float key = crossings[index];
        const std::int8_t direction = directions[index];
        std::int32_t back = index - 1;
        while (back >= 0 && crossings[back] > key) {
          crossings[back + 1] = crossings[back];
          directions[back + 1] = directions[back];
          --back;
        }
        crossings[back + 1] = key;
        directions[back + 1] = direction;
      }

      std::int32_t winding = 0;
      float previous = 0.0f;
      for (std::uint16_t index = 0; index < used; ++index) {
        if (winding != 0) add_span(scratch, width, previous, crossings[index], weight);
        winding += directions[index];
        previous = crossings[index];
      }
    }

    std::uint8_t* row_pixels = pixels + static_cast<std::size_t>(row) * stride;
    for (std::uint16_t x = 0; x < width; ++x) {
      const std::uint64_t accumulated = scratch[x];
      total_q16 += accumulated;
      // Q16 coverage to 0..255, rounded; a full pixel is exactly 65536 and lands on 255.
      const auto value = static_cast<std::uint32_t>((accumulated * 255u + 32768u) / 65536u);
      const auto clamped = static_cast<std::uint8_t>(std::min<std::uint32_t>(value, 255));
      row_pixels[x] = clamped;
      if (clamped > 0) ++result.touched;
      result.peak = std::max(result.peak, clamped);
    }
    result.crossings = std::max(result.crossings, most_crossings);
  }

  result.area_permille =
      static_cast<std::uint32_t>((total_q16 * 1000u + 32768u) / 65536u);
  return result;
}

}  // namespace sculper::shell::text
