// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A TrueType writer for tests: twenty kilobytes of font, assembled byte by byte.
//
// Why not commit a real font? Because a committed font is a licence question, a binary blob in a
// diff, and a moving target when someone replaces it. A font written by the test says exactly what
// the parser is being asked to read: this many glyphs, this contour, this delta encoding. The
// parser is checked against shapes whose area a person can compute with a pencil, which is worth
// more than a screenshot of a letter.
//
// The risk of a writer and a reader written by the same hand is a shared misunderstanding of the
// spec; the mitigation is that the *values* are chosen from the spec (documented next to each
// field) and that the same parser is additionally run against a real font in the manual check
// noted in docs/10.
//
// Everything here is `inline` and header-only so several test files can include it.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace sculper::testing {

struct BuildPoint {
  double x = 0.0;
  double y = 0.0;
  bool on = true;
};

struct BuildContour {
  std::vector<BuildPoint> points;
};

struct BuildComponent {
  std::uint16_t glyph = 0;
  double dx = 0.0;
  double dy = 0.0;
  double scale = 1.0;
  /// Anchor the component by matching point numbers instead of XY offsets. Rare, and the rasteriser
  /// refuses it on purpose - this flag exists to test that refusal.
  bool point_matching = false;
};

/// A contour from explicit on/off-curve points.
inline BuildContour contour(std::initializer_list<BuildPoint> points) {
  BuildContour result;
  result.points.assign(points.begin(), points.end());
  return result;
}

/// A contour from plain coordinates: every point on the curve, which is what a test that counts
/// pixels wants nine times out of ten.
inline BuildContour polygon(std::initializer_list<std::pair<double, double>> points) {
  BuildContour result;
  for (const auto& point : points) result.points.push_back(BuildPoint{point.first, point.second, true});
  return result;
}

/// One glyph as the builder stores it: either contours or components, plus an advance.
struct BuildGlyph {
  std::uint16_t advance = 500;
  std::vector<BuildContour> contours;
  std::vector<BuildComponent> components;
  bool empty = false;
};

class TtfBuilder {
 public:
  TtfBuilder() = default;

  void set_units_per_em(std::uint16_t units) { units_per_em_ = units; }
  void set_ascent(std::int16_t ascent) { ascent_ = ascent; }
  void set_descent(std::int16_t descent) { descent_ = descent; }
  void set_line_gap(std::int16_t gap) { line_gap_ = gap; }
  /// Short `loca` (offsets halved) - the format most fonts use, and a branch the parser has to
  /// get right or every glyph after the first is garbage.
  void set_short_loca(bool short_loca) { short_loca_ = short_loca; }
  /// `numberOfHMetrics` smaller than the glyph count: the tail shares the last advance.
  void set_metrics_count(std::uint16_t count) { metrics_count_ = count; }
  /// A format 12 `cmap` (sequential map groups) instead of format 4.
  void set_format12(bool format12) { format12_ = format12; }
  /// Emit short deltas and repeated flags; off means every point takes two bytes per delta.
  void set_compress(bool compress) { compress_ = compress; }
  void set_num_glyphs(std::uint16_t glyphs) {
    declared_glyphs_ = glyphs;
    declared_set_ = true;
  }

  std::uint16_t add_glyph(std::uint16_t advance, std::vector<BuildContour> contours) {
    BuildGlyph glyph;
    glyph.advance = advance;
    glyph.contours = std::move(contours);
    glyphs_.push_back(std::move(glyph));
    return static_cast<std::uint16_t>(glyphs_.size() - 1);
  }

  std::uint16_t add_composite(std::uint16_t advance, std::vector<BuildComponent> components) {
    BuildGlyph glyph;
    glyph.advance = advance;
    glyph.components = std::move(components);
    glyphs_.push_back(std::move(glyph));
    return static_cast<std::uint16_t>(glyphs_.size() - 1);
  }

  /// A glyph whose two `loca` entries are equal: no outline at all.
  std::uint16_t add_empty(std::uint16_t advance) {
    BuildGlyph glyph;
    glyph.advance = advance;
    glyph.empty = true;
    glyphs_.push_back(std::move(glyph));
    return static_cast<std::uint16_t>(glyphs_.size() - 1);
  }

  /// One segment covering consecutive codepoints, with a `glyphIdArray` (idRangeOffset != 0).
  void map_range(std::uint32_t first, const std::vector<std::uint16_t>& glyphs) {
    if (glyphs.empty()) return;
    Segment segment;
    segment.start = first;
    segment.end = first + static_cast<std::uint32_t>(glyphs.size()) - 1;
    segment.glyphs = glyphs;
    segments_.push_back(segment);
  }

  void map(std::uint32_t codepoint, std::uint16_t glyph) {
    Segment segment;
    segment.start = codepoint;
    segment.end = codepoint;
    segment.glyphs = {glyph};
    segments_.push_back(segment);
  }

  /// Drop a table from the directory (to test what a font missing it does).
  void omit(const std::string& tag) { omitted_.push_back(tag); }

  std::uint16_t glyph_count() const { return static_cast<std::uint16_t>(glyphs_.size()); }

  std::vector<std::uint8_t> build() const {
    std::vector<std::uint8_t> glyf;
    std::vector<std::uint32_t> loca;
    loca.reserve(glyphs_.size() + 1);
    for (const BuildGlyph& glyph : glyphs_) {
      loca.push_back(static_cast<std::uint32_t>(glyf.size()));
      if (glyph.empty) continue;
      std::vector<std::uint8_t> data;
      if (!glyph.contours.empty()) {
        encode_simple(glyph, data);
      } else {
        encode_composite(glyph, data);
      }
      glyf.insert(glyf.end(), data.begin(), data.end());
      while (glyf.size() % 4 != 0) glyf.push_back(0);  // keep every offset a multiple of two
    }
    loca.push_back(static_cast<std::uint32_t>(glyf.size()));

    std::vector<std::uint8_t> loca_bytes;
    for (std::uint32_t offset : loca) {
      if (short_loca_) {
        put16(loca_bytes, static_cast<std::uint16_t>(offset / 2));
      } else {
        put32(loca_bytes, offset);
      }
    }

    std::vector<std::uint8_t> head;
    put32(head, 0x00010000);  // version 1.0
    put32(head, 0x00010000);  // fontRevision
    put32(head, 0);           // checkSumAdjustment: not verified by the parser, documented here
    put32(head, 0x5F0F3CF5);  // magicNumber: the one field every font has and nobody checks
    put16(head, 0);           // flags
    put16(head, units_per_em_);
    put64(head, 0);  // created
    put64(head, 0);  // modified
    const Bounds bbox = bounds();
    put16(head, static_cast<std::uint16_t>(static_cast<std::int16_t>(bbox.x_min)));
    put16(head, static_cast<std::uint16_t>(static_cast<std::int16_t>(bbox.y_min)));
    put16(head, static_cast<std::uint16_t>(static_cast<std::int16_t>(bbox.x_max)));
    put16(head, static_cast<std::uint16_t>(static_cast<std::int16_t>(bbox.y_max)));
    put16(head, 0);  // macStyle
    put16(head, 8);  // lowestRecPPEM
    put16(head, 2);  // fontDirectionHint
    put16(head, short_loca_ ? 0 : 1);
    put16(head, 0);  // glyphDataFormat

    std::vector<std::uint8_t> maxp;
    put32(maxp, 0x00010000);
    put16(maxp, declared_set_ ? declared_glyphs_ : glyph_count());
    for (int index = 0; index < 13; ++index) put16(maxp, 0);

    std::vector<std::uint8_t> hhea;
    put32(hhea, 0x00010000);
    put16(hhea, static_cast<std::uint16_t>(ascent_));
    put16(hhea, static_cast<std::uint16_t>(-descent_));  // the field is negative for a descent
    put16(hhea, static_cast<std::uint16_t>(line_gap_));
    put16(hhea, max_advance());
    put16(hhea, 0);  // minLeftSideBearing
    put16(hhea, 0);  // minRightSideBearing
    put16(hhea, 0);  // xMaxExtent
    put16(hhea, 1);  // caretSlopeRise
    put16(hhea, 0);  // caretSlopeRun
    put16(hhea, 0);  // caretOffset
    put16(hhea, 0);
    put16(hhea, 0);
    put16(hhea, 0);
    put16(hhea, 0);  // reserved
    put16(hhea, 0);  // metricDataFormat
    const std::uint16_t metrics =
        metrics_count_ != 0 ? std::min<std::uint16_t>(metrics_count_, glyph_count()) : glyph_count();
    put16(hhea, metrics);

    std::vector<std::uint8_t> hmtx;
    for (std::uint16_t index = 0; index < glyph_count(); ++index) {
      put16(hmtx, glyphs_[index].advance);
      put16(hmtx, 0);  // leftSideBearing
    }

    std::vector<std::uint8_t> cmap;
    put16(cmap, 0);  // version
    put16(cmap, 1);  // one subtable
    put16(cmap, 3);  // platform: Windows
    put16(cmap, format12_ ? 10 : 1);
    put32(cmap, 12);
    if (format12_) {
      encode_cmap12(cmap);
    } else {
      encode_cmap4(cmap);
    }

    std::vector<std::uint8_t> out;
    struct Table {
      std::string tag;
      const std::vector<std::uint8_t>* bytes;
    };
    const Table tables[] = {
        {"cmap", &cmap}, {"glyf", &glyf}, {"head", &head}, {"hhea", &hhea},
        {"hmtx", &hmtx}, {"loca", &loca_bytes}, {"maxp", &maxp},
    };

    put32(out, 0x00010000);
    put16(out, static_cast<std::uint16_t>(7));
    put16(out, 0);  // searchRange: a reader that needs it is a reader that is looking for trouble
    put16(out, 0);
    put16(out, 0);

    // Records first, then the payloads in the same order; the directory is written with real
    // offsets, computed in a second pass.
    std::vector<std::uint8_t> directory;
    std::uint32_t payload = 12 + 7 * 16;
    for (const Table& table : tables) {
      const bool dropped = std::find(omitted_.begin(), omitted_.end(), table.tag) != omitted_.end();
      const std::uint32_t start = payload;
      const auto length = static_cast<std::uint32_t>(table.bytes->size());
      for (char letter : table.tag) directory.push_back(static_cast<std::uint8_t>(letter));
      put32(directory, checksum(*table.bytes));
      put32(directory, dropped ? 0 : start);
      put32(directory, dropped ? 0 : length);
      payload += length;
      while (payload % 4 != 0) ++payload;
    }
    out.insert(out.end(), directory.begin(), directory.end());
    for (const Table& table : tables) {
      out.insert(out.end(), table.bytes->begin(), table.bytes->end());
      while (out.size() % 4 != 0) out.push_back(0);
    }
    return out;
  }

 private:
  struct Segment {
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    std::vector<std::uint16_t> glyphs;
  };

  struct Bounds {
    double x_min = 0;
    double y_min = 0;
    double x_max = 0;
    double y_max = 0;
  };

  // ---- byte helpers -------------------------------------------------------------------------

  static void put16(std::vector<std::uint8_t>& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value >> 8));
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
  }

  static void put32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
  }

  static void put64(std::vector<std::uint8_t>& out, std::uint64_t value) {
    put32(out, static_cast<std::uint32_t>(value >> 32));
    put32(out, static_cast<std::uint32_t>(value & 0xFFFFFFFFu));
  }

  static std::uint32_t checksum(const std::vector<std::uint8_t>& bytes) {
    std::uint32_t sum = 0;
    for (std::size_t index = 0; index < bytes.size(); index += 4) {
      std::uint32_t word = 0;
      for (std::size_t byte = 0; byte < 4; ++byte) {
        word <<= 8;
        if (index + byte < bytes.size()) word |= bytes[index + byte];
      }
      sum += word;
    }
    return sum;
  }

  // ---- glyphs -------------------------------------------------------------------------------

  Bounds bounds() const {
    Bounds box;
    bool first = true;
    for (const BuildGlyph& glyph : glyphs_) {
      for (const BuildContour& contour : glyph.contours) {
        for (const BuildPoint& point : contour.points) {
          if (first) {
            box = Bounds{point.x, point.y, point.x, point.y};
            first = false;
          } else {
            box.x_min = std::min(box.x_min, point.x);
            box.y_min = std::min(box.y_min, point.y);
            box.x_max = std::max(box.x_max, point.x);
            box.y_max = std::max(box.y_max, point.y);
          }
        }
      }
    }
    return box;
  }

  std::uint16_t max_advance() const {
    std::uint16_t maximum = 0;
    for (const BuildGlyph& glyph : glyphs_) maximum = std::max(maximum, glyph.advance);
    return maximum;
  }

  void encode_simple(const BuildGlyph& glyph, std::vector<std::uint8_t>& out) const {
    std::vector<std::int32_t> xs;
    std::vector<std::int32_t> ys;
    std::vector<bool> on;
    std::vector<std::uint16_t> ends;
    for (const BuildContour& contour : glyph.contours) {
      for (const BuildPoint& point : contour.points) {
        xs.push_back(static_cast<std::int32_t>(point.x));
        ys.push_back(static_cast<std::int32_t>(point.y));
        on.push_back(point.on);
      }
      ends.push_back(static_cast<std::uint16_t>(xs.size() - 1));
    }

    put16(out, static_cast<std::uint16_t>(glyph.contours.size()));
    std::int32_t x_min = 0;
    std::int32_t y_min = 0;
    std::int32_t x_max = 0;
    std::int32_t y_max = 0;
    if (!xs.empty()) {
      x_min = *std::min_element(xs.begin(), xs.end());
      y_min = *std::min_element(ys.begin(), ys.end());
      x_max = *std::max_element(xs.begin(), xs.end());
      y_max = *std::max_element(ys.begin(), ys.end());
    }
    put16(out, static_cast<std::uint16_t>(static_cast<std::int16_t>(x_min)));
    put16(out, static_cast<std::uint16_t>(static_cast<std::int16_t>(y_min)));
    put16(out, static_cast<std::uint16_t>(static_cast<std::int16_t>(x_max)));
    put16(out, static_cast<std::uint16_t>(static_cast<std::int16_t>(y_max)));
    for (std::uint16_t end : ends) put16(out, end);
    put16(out, 0);  // instructionLength: no hinting program

    std::vector<std::uint8_t> flags;
    std::vector<std::uint8_t> x_bytes;
    std::vector<std::uint8_t> y_bytes;
    std::int32_t previous_x = 0;
    std::int32_t previous_y = 0;
    for (std::size_t index = 0; index < xs.size(); ++index) {
      std::uint8_t flag = on[index] ? 0x01 : 0x00;
      const std::int32_t dx = xs[index] - previous_x;
      const std::int32_t dy = ys[index] - previous_y;
      previous_x = xs[index];
      previous_y = ys[index];

      if (compress_ && dx == 0) {
        flag |= 0x10;  // the same x as the point before
      } else if (compress_ && dx > -256 && dx < 256) {
        flag |= 0x02 | (dx > 0 ? 0x10 : 0x00);
        x_bytes.push_back(static_cast<std::uint8_t>(dx < 0 ? -dx : dx));
      } else {
        put16(x_bytes, static_cast<std::uint16_t>(static_cast<std::int16_t>(dx)));
      }

      if (compress_ && dy == 0) {
        flag |= 0x20;
      } else if (compress_ && dy > -256 && dy < 256) {
        flag |= 0x04 | (dy > 0 ? 0x20 : 0x00);
        y_bytes.push_back(static_cast<std::uint8_t>(dy < 0 ? -dy : dy));
      } else {
        put16(y_bytes, static_cast<std::uint16_t>(static_cast<std::int16_t>(dy)));
      }
      flags.push_back(flag);
    }

    // Flag array with the REPEAT bit: a run of identical flags costs two bytes, not one per point.
    for (std::size_t index = 0; index < flags.size();) {
      std::size_t run = 1;
      while (index + run < flags.size() && flags[index + run] == flags[index] && run < 256) ++run;
      if (run > 1) {
        out.push_back(static_cast<std::uint8_t>(flags[index] | 0x08));
        out.push_back(static_cast<std::uint8_t>(run - 1));
      } else {
        out.push_back(flags[index]);
      }
      index += run;
    }
    out.insert(out.end(), x_bytes.begin(), x_bytes.end());
    out.insert(out.end(), y_bytes.begin(), y_bytes.end());
  }

  void encode_composite(const BuildGlyph& glyph, std::vector<std::uint8_t>& out) const {
    put16(out, 0xFFFF);  // numberOfContours = -1
    const Bounds box = composite_bounds(glyph);
    put16(out, static_cast<std::uint16_t>(static_cast<std::int16_t>(box.x_min)));
    put16(out, static_cast<std::uint16_t>(static_cast<std::int16_t>(box.y_min)));
    put16(out, static_cast<std::uint16_t>(static_cast<std::int16_t>(box.x_max)));
    put16(out, static_cast<std::uint16_t>(static_cast<std::int16_t>(box.y_max)));

    for (std::size_t index = 0; index < glyph.components.size(); ++index) {
      const BuildComponent& component = glyph.components[index];
      const bool more = index + 1 < glyph.components.size();
      const bool scaled = std::abs(component.scale - 1.0) > 1e-6 && !component.point_matching;
      std::uint16_t flags = 0x0001;  // arguments are 16-bit words
      if (!component.point_matching) flags = static_cast<std::uint16_t>(flags | 0x0002);
      if (more) flags |= 0x0020;
      if (scaled) flags |= 0x0008;
      put16(out, flags);
      put16(out, component.glyph);
      put16(out, static_cast<std::uint16_t>(static_cast<std::int16_t>(component.dx)));
      put16(out, static_cast<std::uint16_t>(static_cast<std::int16_t>(component.dy)));
      if (scaled) {
        // F2Dot14 covers [-2, 2): 2.0 and larger are not representable, and writing 0x8000 for
        // them would silently mean -2.0. Clamped instead, and the write is 1:1 testable.
        const double limit = component.scale > 1.9999 ? 1.9999 : (component.scale < -2.0 ? -2.0 : component.scale);
        put16(out, static_cast<std::uint16_t>(static_cast<std::int16_t>(limit * 16384.0)));
      }
    }
  }

  Bounds composite_bounds(const BuildGlyph& glyph) const {
    Bounds box;
    bool first = true;
    for (const BuildComponent& component : glyph.components) {
      if (component.glyph >= glyphs_.size()) continue;
      for (const BuildContour& contour : glyphs_[component.glyph].contours) {
        for (const BuildPoint& point : contour.points) {
          const double x = point.x * component.scale + component.dx;
          const double y = point.y * component.scale + component.dy;
          if (first) {
            box = Bounds{x, y, x, y};
            first = false;
          } else {
            box.x_min = std::min(box.x_min, x);
            box.y_min = std::min(box.y_min, y);
            box.x_max = std::max(box.x_max, x);
            box.y_max = std::max(box.y_max, y);
          }
        }
      }
    }
    return box;
  }

  // ---- cmap ---------------------------------------------------------------------------------

  void encode_cmap4(std::vector<std::uint8_t>& out) const {
    std::vector<Segment> segments = segments_;
    Segment terminator;
    terminator.start = 0xFFFF;
    terminator.end = 0xFFFF;
    terminator.glyphs = {0};
    segments.push_back(terminator);
    std::sort(segments.begin(), segments.end(),
              [](const Segment& left, const Segment& right) { return left.end < right.end; });

    const auto count = static_cast<std::uint16_t>(segments.size());
    // Ranged segments (idRangeOffset != 0) need their index into the trailing glyph array before
    // any byte is written; mixing the two kinds is what makes a hand-built cmap worth testing.
    std::vector<std::uint16_t> array_index(count, 0xFFFF);
    std::vector<std::uint16_t> glyph_array;
    for (std::uint16_t index = 0; index < count; ++index) {
      if (segments[index].glyphs.size() <= 1) continue;
      array_index[index] = static_cast<std::uint16_t>(glyph_array.size());
      for (std::uint16_t glyph : segments[index].glyphs) glyph_array.push_back(glyph);
    }

    put16(out, 4);  // format
    put16(out, static_cast<std::uint16_t>(16 + count * 8 + glyph_array.size() * 2));
    put16(out, 0);  // language
    put16(out, static_cast<std::uint16_t>(count * 2));  // segCountX2

    std::uint16_t power = 1;
    std::uint16_t selector = 0;
    while (static_cast<std::uint32_t>(power) * 2 <= count) {
      power = static_cast<std::uint16_t>(power * 2);
      ++selector;
    }
    put16(out, static_cast<std::uint16_t>(power * 2));  // searchRange
    put16(out, selector);                               // entrySelector
    put16(out, static_cast<std::uint16_t>(count * 2 - power * 2));

    // Format 4 is the BMP format: a codepoint above 0xFFFF does not fit and is truncated here.
    // The parser's format 4 path refuses such a codepoint instead of trusting the truncated map.
    for (const Segment& segment : segments) put16(out, static_cast<std::uint16_t>(segment.end));
    put16(out, 0);  // reservedPad
    for (const Segment& segment : segments) put16(out, static_cast<std::uint16_t>(segment.start));
    for (std::uint16_t index = 0; index < count; ++index) {
      const bool single = segments[index].glyphs.size() <= 1;
      // idDelta maps the codepoint directly; a ranged segment adds its glyph from the array
      // instead, so its delta is zero.
      std::uint16_t delta = 0;
      if (single && !segments[index].glyphs.empty()) {
        delta = static_cast<std::uint16_t>(segments[index].glyphs[0] -
                                           static_cast<std::uint16_t>(segments[index].start));
      }
      put16(out, delta);
    }
    for (std::uint16_t index = 0; index < count; ++index) {
      if (array_index[index] == 0xFFFF) {
        put16(out, 0);
      } else {
        // The offset is relative to this very entry, so it covers the rest of the array plus the
        // glyphs in front of this segment's own block.
        put16(out, static_cast<std::uint16_t>((count - index) * 2 + array_index[index] * 2));
      }
    }
    for (std::uint16_t glyph : glyph_array) put16(out, glyph);
  }

  void encode_cmap12(std::vector<std::uint8_t>& out) const {
    std::vector<Segment> segments = segments_;
    std::sort(segments.begin(), segments.end(),
              [](const Segment& left, const Segment& right) { return left.start < right.start; });
    // A format 12 group is a range with consecutive glyphs; a one-glyph segment is a group of one.
    struct Group {
      std::uint32_t start = 0;
      std::uint32_t end = 0;
      std::uint32_t first = 0;
    };
    std::vector<Group> groups;
    for (const Segment& segment : segments) {
      const std::uint32_t first = segment.glyphs.empty() ? 0u : segment.glyphs[0];
      groups.push_back(Group{segment.start, segment.end, first});
    }
    put16(out, 12);
    put16(out, 0);  // reserved
    put32(out, static_cast<std::uint32_t>(16 + groups.size() * 12));
    put32(out, 0);  // language
    put32(out, static_cast<std::uint32_t>(groups.size()));
    for (const Group& group : groups) {
      put32(out, group.start);
      put32(out, group.end);
      put32(out, group.first);
    }
  }

  std::uint16_t units_per_em_ = 1000;
  std::int16_t ascent_ = 800;
  std::int16_t descent_ = 200;
  std::int16_t line_gap_ = 90;
  bool short_loca_ = false;
  bool compress_ = true;
  bool format12_ = false;
  std::uint16_t metrics_count_ = 0;
  std::uint16_t declared_glyphs_ = 0;
  bool declared_set_ = false;
  std::vector<BuildGlyph> glyphs_;
  std::vector<Segment> segments_;
  std::vector<std::string> omitted_;
};

}  // namespace sculper::testing
