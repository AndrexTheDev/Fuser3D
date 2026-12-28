// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the 3D viewport's overlay pass.
//
// A viewport draws an image nobody here produces, and an overlay that is pure geometry on top of it.
// The claims: the gizmo's balls stay on their orbit and never touch each other, the 2D cursor is
// clamped and never lost, handles are culled by their centre and clipped by the image, and the thing
// on top is the thing a click hits. All of it at seven scales.
//
// Run: make -C sculper/tests test

#include "../shell/editors/viewport_draw.h"

#include "../shell/text/font.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using sculper::shell::DisplayList;
using sculper::shell::Item;
using sculper::shell::ItemId;
using sculper::shell::Point;
using sculper::shell::Rect;
using sculper::shell::Rgba;
using sculper::shell::Scaler;
using sculper::shell::text::Font;
using sculper::shell::text::FontMetrics;
using sculper::shell::text::GlyphMetrics;
using sculper::shell::editors::axis_ball;
using sculper::shell::editors::cursor_rect;
using sculper::shell::editors::default_viewport_style;
using sculper::shell::editors::draw_viewport;
using sculper::shell::editors::GizmoAxis;
using sculper::shell::editors::gizmo_centre;
using sculper::shell::editors::gizmo_extent;
using sculper::shell::editors::handle_rect;
using sculper::shell::editors::handle_visible;
using sculper::shell::editors::header_rect;
using sculper::shell::editors::hit_test;
using sculper::shell::editors::image_rect;
using sculper::shell::editors::ViewAxis;
using sculper::shell::editors::view_axis_name;
using sculper::shell::editors::ViewportDraw;
using sculper::shell::editors::ViewportHandle;
using sculper::shell::editors::ViewportHit;
using sculper::shell::editors::ViewportLabels;
using sculper::shell::editors::draw_marquee;
using sculper::shell::editors::draw_redo_panel;
using sculper::shell::editors::RedoPanelDraw;
using sculper::shell::editors::ViewportPalette;
using sculper::shell::editors::ViewportPart;
using sculper::shell::editors::viewport_part_name;
using sculper::shell::editors::ViewportStyle;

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
#define CHECK_NEAR(a, b, tol) check(std::fabs((a) - (b)) <= (tol), #a " ~= " #b, __LINE__)

/// A fixed-width font: advance 7, glyph 5x9, ascent 7, descent 2, gap 1 (line height 10).
class TestFont final : public Font {
 public:
  const FontMetrics& metrics() const override { return metrics_; }
  std::uint16_t glyph(std::uint32_t codepoint) const override {
    return static_cast<std::uint16_t>(codepoint);
  }
  GlyphMetrics glyph_metrics(std::uint16_t glyph_id) const override {
    GlyphMetrics metrics;
    metrics.advance = 7;
    metrics.bearing_x = 1;
    metrics.bearing_y = 7;
    metrics.width = 5;
    metrics.height = 9;
    if (glyph_id == ' ') {
      metrics.width = 0;
      metrics.height = 0;
    }
    return metrics;
  }
  Rect region(std::uint16_t glyph_id) const override {
    if (glyph_id == ' ') return Rect{};
    const std::uint16_t g = glyph_id;
    return Rect{static_cast<std::int32_t>(g % 16) * 6, static_cast<std::int32_t>(g / 16) * 10, 5, 9};
  }
  std::uint32_t atlas() const override { return 1; }
  std::int16_t kerning(std::uint16_t, std::uint16_t) const override { return 0; }

 private:
  FontMetrics metrics_{7, 2, 1};
};

TestFont g_font;

struct Recorder {
  static constexpr std::uint32_t kCapacity = 4096;
  Item items[kCapacity]{};
  ItemId ids[kCapacity]{};
  DisplayList list{items, ids, kCapacity};
  std::uint32_t count() const { return list.size(); }
  const Item& item(std::uint32_t index) const { return *list.item_at(index); }
  std::uint32_t count_with(const Rgba& colour) const {
    std::uint32_t found = 0;
    for (std::uint32_t index = 0; index < count(); ++index) {
      if (item(index).color == colour) ++found;
    }
    return found;
  }
};

constexpr Rect kRegion{0, 0, 400, 300};

ViewportLabels labels() {
  ViewportLabels out;
  out.mode = "Object Mode";
  out.engine = "Solid";
  out.view = "User Perspective";
  return out;
}

GizmoAxis g_axes[3]{};

ViewportDraw draw(const Rect& region, const ViewportHandle* handles, std::uint32_t count,
                  const Point& cursor, Recorder& recorder, const Font* font = nullptr,
                  const Scaler& scaler = Scaler(1.0f), const GizmoAxis* axes = g_axes) {
  return draw_viewport(region, labels(), axes, handles, count, cursor, default_viewport_style(),
                       scaler, ViewportPalette{}, font, recorder.list);
}

ViewportHit hit(const Rect& region, const Point& point, const ViewportHandle* handles,
                std::uint32_t count, const Point& cursor, const Scaler& scaler = Scaler(1.0f)) {
  return hit_test(region, point, g_axes, handles, count, cursor, default_viewport_style(), scaler);
}

bool inside(const Rect& inner, const Rect& outer) {
  return inner.x >= outer.x && inner.y >= outer.y && inner.right() <= outer.right() &&
         inner.bottom() <= outer.bottom();
}

Point centre_of(const Rect& rect) { return Point{rect.x + rect.w / 2, rect.y + rect.h / 2}; }

// ---------------------------------------------------------------------------------------------
// Metrics
// ---------------------------------------------------------------------------------------------

void test_the_header_and_the_image_share_the_region() {
  const ViewportStyle& style = default_viewport_style();
  const Scaler scaler(1.0f);
  const Rect header = header_rect(kRegion, style, scaler);
  const Rect image = image_rect(kRegion, style, scaler);

  CHECK(header.y == kRegion.y);
  CHECK(header.h == 24);
  CHECK(image.y == header.bottom());
  CHECK(image.bottom() == kRegion.bottom());
  CHECK(header.w == kRegion.w);
  CHECK(image.w == kRegion.w);
  // Header and image together are the region: no gap, no overlap.
  CHECK(header.h + image.h == kRegion.h);

  // A region too flat for a header keeps its image.
  const Rect flat{0, 0, 400, 24};
  CHECK(header_rect(flat, style, scaler).empty());
  CHECK(image_rect(flat, style, scaler).y == flat.y);
  CHECK(image_rect(flat, style, scaler).h == flat.h);
  // A region with no area has neither.
  CHECK(header_rect(Rect{}, style, scaler).empty());
  CHECK(image_rect(Rect{}, style, scaler).empty());
}

void test_the_image_rect_is_the_region_under_the_header() {
  // The picture occupies the region minus the header, at every scale: the header is chrome and the
  // model must not be drawn behind it.
  const ViewportStyle& style = default_viewport_style();
  for (float scale : {1.0f, 1.25f, 1.5f, 2.0f, 2.5f}) {
    const Scaler scaler(scale);
    const Rect image = viewport_image_rect(kRegion, style, scaler);
    CHECK(image == image_rect(kRegion, style, scaler));
    CHECK(inside(image, kRegion));
    CHECK(image.y == header_rect(kRegion, style, scaler).bottom());
  }
  CHECK(viewport_image_rect(Rect{}, style, Scaler(1.0f)).empty());

  // The overlay can be told to leave the ground empty, which is how the model shows through: exactly
  // one item fewer, and the flag says which kind of pass it was.
  Recorder filled;
  const ViewportDraw painted =
      draw_viewport(kRegion, labels(), g_axes, nullptr, 0, Point{200, 150}, style, Scaler(1.0f),
                    ViewportPalette{}, nullptr, filled.list, true);
  CHECK(painted.image_painted);
  Recorder empty;
  const ViewportDraw bare =
      draw_viewport(kRegion, labels(), g_axes, nullptr, 0, Point{200, 150}, style, Scaler(1.0f),
                    ViewportPalette{}, nullptr, empty.list, false);
  CHECK(!bare.image_painted);
  CHECK(empty.count() + 1 == filled.count());
  // The header is still there in both: leaving the ground out is not leaving the chrome out.
  CHECK(filled.count_with(ViewportPalette{}.header) == 1);
  CHECK(empty.count_with(ViewportPalette{}.header) == 1);
  CHECK(bare.dropped == 0);
}

void test_the_metrics_scale() {
  const ViewportStyle& style = default_viewport_style();
  CHECK(header_rect(kRegion, style, Scaler(2.0f)).h == 48);
  CHECK(gizmo_extent(style, Scaler(1.0f)) == 18);   // orbit 13 + ball 5
  CHECK(gizmo_extent(style, Scaler(2.0f)) == 36);
  CHECK(std::string(view_axis_name(ViewAxis::kY)) == "Y");
  CHECK(std::string(viewport_part_name(ViewportPart::kCursor)) == "cursor");
}

// ---------------------------------------------------------------------------------------------
// The navigation gizmo
// ---------------------------------------------------------------------------------------------

void test_the_balls_sit_on_their_orbit_and_do_not_touch() {
  const ViewportStyle& style = default_viewport_style();
  for (float scale : {0.5f, 1.0f, 1.25f, 1.5f, 2.0f, 2.5f}) {
    const Scaler scaler(scale);
    const Point centre = gizmo_centre(kRegion, style, scaler);
    const auto orbit = static_cast<double>(scaler.px(style.orbit));
    Rect balls[3];
    for (std::uint32_t index = 0; index < 3; ++index) {
      const auto axis = static_cast<ViewAxis>(index);
      balls[index] = axis_ball(kRegion, axis, style, scaler);
      CHECK(!balls[index].empty());
      CHECK(inside(balls[index], kRegion));
      // The ball's centre is on the orbit, within the rounding of one pixel.
      const Point at = centre_of(balls[index]);
      const double dx = at.x - centre.x;
      const double dy = at.y - centre.y;
      CHECK_NEAR(std::sqrt(dx * dx + dy * dy), orbit, 1.5);
      CHECK(balls[index].w == balls[index].h);  // a ball is round
    }
    // 120 degrees apart: the dot product of two unit vectors is cos(120) = -0.5.
    const Point a = centre_of(balls[0]);
    const Point b = centre_of(balls[1]);
    const Point c = centre_of(balls[2]);
    const auto dot = [&](const Point& p, const Point& q) {
      const double px = p.x - centre.x;
      const double py = p.y - centre.y;
      const double qx = q.x - centre.x;
      const double qy = q.y - centre.y;
      return (px * qx + py * qy) / (orbit * orbit);
    };
    CHECK_NEAR(dot(a, b), -0.5, 0.15);
    CHECK_NEAR(dot(b, c), -0.5, 0.15);
    CHECK_NEAR(dot(a, c), -0.5, 0.15);
    // And they are separate targets: a gizmo whose balls overlap is a gizmo with one clickable axis.
    for (std::uint32_t left = 0; left < 3; ++left) {
      for (std::uint32_t right = left + 1; right < 3; ++right) {
        const bool apart = balls[left].right() <= balls[right].x ||
                           balls[right].right() <= balls[left].x ||
                           balls[left].bottom() <= balls[right].y ||
                           balls[right].bottom() <= balls[left].y;
        CHECK(apart);
      }
    }
  }
}

void test_the_gizmo_stays_inside_the_image_and_out_of_the_header() {
  const ViewportStyle& style = default_viewport_style();
  const Scaler scaler(1.0f);
  const Rect image = image_rect(kRegion, style, scaler);
  for (std::uint32_t index = 0; index < 3; ++index) {
    const Rect ball = axis_ball(kRegion, static_cast<ViewAxis>(index), style, scaler);
    CHECK(inside(ball, image));
    CHECK(ball.y >= image.y);  // never over the header
  }

  // A region too small for the gizmo gets none, instead of one that spills into the image. The
  // gizmo needs 2 * (orbit + ball) = 36 device pixels at 100 %.
  const Rect tiny{0, 0, 30, 200};
  CHECK(axis_ball(tiny, ViewAxis::kX, style, scaler).empty());
  Recorder recorder;
  const ViewportDraw drawn = draw(tiny, nullptr, 0, Point{20, 100}, recorder);
  CHECK(!drawn.gizmo);
  CHECK(drawn.balls == 0);

  // Wide enough, and it is back.
  const Rect wide{0, 0, 80, 200};
  Recorder wide_recorder;
  const ViewportDraw wide_drawn = draw(wide, nullptr, 0, Point{40, 100}, wide_recorder);
  CHECK(wide_drawn.gizmo);
  CHECK(wide_drawn.balls == 3);
}

void test_a_hidden_axis_is_not_drawn_and_not_hit() {
  GizmoAxis axes[3];
  axes[1].hidden = true;
  Recorder recorder;
  const ViewportDraw drawn =
      draw_viewport(kRegion, labels(), axes, nullptr, 0, Point{20, 100}, default_viewport_style(),
                    Scaler(1.0f), ViewportPalette{}, nullptr, recorder.list);
  CHECK(drawn.balls == 2);

  const Point y_ball = centre_of(axis_ball(kRegion, ViewAxis::kY, default_viewport_style(),
                                           Scaler(1.0f)));
  const ViewportHit found =
      hit_test(kRegion, y_ball, axes, nullptr, 0, Point{20, 100}, default_viewport_style(),
               Scaler(1.0f));
  CHECK(found.part != ViewportPart::kAxis);  // hidden: the click falls through to the image
  CHECK(found.part == ViewportPart::kImage);

  // The visible ones still work.
  const Point x_ball = centre_of(axis_ball(kRegion, ViewAxis::kX, default_viewport_style(),
                                           Scaler(1.0f)));
  const ViewportHit x_hit =
      hit_test(kRegion, x_ball, axes, nullptr, 0, Point{20, 100}, default_viewport_style(),
               Scaler(1.0f));
  CHECK(x_hit.part == ViewportPart::kAxis);
  CHECK(x_hit.axis == ViewAxis::kX);
}

// ---------------------------------------------------------------------------------------------
// The 2D cursor
// ---------------------------------------------------------------------------------------------

void test_the_cursor_is_clamped_and_never_lost() {
  const ViewportStyle& style = default_viewport_style();
  const Scaler scaler(1.0f);
  const Rect image = image_rect(kRegion, style, scaler);

  const Point middle{200, 150};
  const Rect centred = cursor_rect(kRegion, middle, style, scaler);
  CHECK(centred.w == 11);
  CHECK(centred.h == 11);
  CHECK(centre_of(centred).x == middle.x);

  // Dragged far past every edge: still a square of its own size, still inside the image.
  for (const Point& outside : {Point{-500, 150}, Point{900, 150}, Point{200, -500}, Point{200, 900},
                               Point{-500, -500}, Point{900, 900}}) {
    const Rect rect = cursor_rect(kRegion, outside, style, scaler);
    CHECK(!rect.empty());
    CHECK(rect.w == 11);
    CHECK(inside(rect, image));
  }
  CHECK(cursor_rect(kRegion, Point{-500, 150}, style, scaler).x == image.x);
  CHECK(cursor_rect(kRegion, Point{900, 150}, style, scaler).right() == image.right());
  CHECK(cursor_rect(kRegion, Point{200, -500}, style, scaler).y == image.y);
  CHECK(cursor_rect(kRegion, Point{200, 900}, style, scaler).bottom() == image.bottom());

  // A cursor smaller than the region at 50 % is still two pixels, not one.
  const Rect small = cursor_rect(kRegion, middle, style, Scaler(0.5f));
  CHECK(small.w >= 2 && small.h >= 2);
  CHECK(small.w == small.h);
}

void test_a_click_on_the_cursor_is_the_cursor() {
  const Point cursor{120, 140};
  const Rect box = cursor_rect(kRegion, cursor, default_viewport_style(), Scaler(1.0f));
  const ViewportHit found = hit(kRegion, centre_of(box), nullptr, 0, cursor);
  CHECK(found.part == ViewportPart::kCursor);
  // The border of the box is inside it as well; one pixel past it is the image.
  CHECK(hit(kRegion, Point{box.x, box.y}, nullptr, 0, cursor).part == ViewportPart::kCursor);
  CHECK(hit(kRegion, Point{box.right() + 40, box.y + 40}, nullptr, 0, cursor).part ==
        ViewportPart::kImage);
}

// ---------------------------------------------------------------------------------------------
// Projected handles
// ---------------------------------------------------------------------------------------------

void test_a_handle_is_culled_by_its_centre() {
  const Rect image = image_rect(kRegion, default_viewport_style(), Scaler(1.0f));
  ViewportHandle handle;
  handle.at = Point{100, 100};
  CHECK(handle_visible(handle, image));
  handle.at = Point{image.right() - 1, image.bottom() - 1};
  CHECK(handle_visible(handle, image));
  handle.at = Point{image.right(), 100};  // one pixel past the edge: outside
  CHECK(!handle_visible(handle, image));
  handle.at = Point{image.x - 1, 100};
  CHECK(!handle_visible(handle, image));
  handle.at = Point{100, image.y - 1};
  CHECK(!handle_visible(handle, image));  // the header is not the image
  handle.at = Point{100, 100};
  handle.hidden = true;
  CHECK(!handle_visible(handle, image));
}

void test_the_draw_culls_and_keeps_counting() {
  std::vector<ViewportHandle> handles(11);
  for (std::uint32_t index = 0; index < 11; ++index) {
    handles[index].at = Point{static_cast<std::int32_t>(index) * 50 - 50, 150};
    handles[index].kind = static_cast<std::uint8_t>(index);
  }
  handles[10].hidden = true;
  Recorder recorder;
  const ViewportDraw drawn = draw(kRegion, handles.data(), 11, Point{-1000, -1000}, recorder);

  CHECK(drawn.handles + drawn.culled == 11);
  // x = -50, 400 and 450 are outside the image (its right edge is exclusive), and 450 is hidden too.
  CHECK(drawn.handles == 8);
  CHECK(drawn.culled == 3);

  const Rect image = image_rect(kRegion, default_viewport_style(), Scaler(1.0f));
  const ViewportPalette palette;
  std::uint32_t dots = 0;
  for (std::uint32_t index = 0; index < recorder.count(); ++index) {
    if (recorder.item(index).color != palette.dot) continue;
    ++dots;
    CHECK(inside(recorder.item(index).rect, image));
  }
  CHECK(dots == 8);
}

void test_a_handle_never_shrinks_below_two_pixels() {
  const ViewportStyle& style = default_viewport_style();
  for (float scale : {0.25f, 0.5f, 1.0f, 2.5f}) {
    const Scaler scaler(scale);
    ViewportHandle handle;
    handle.at = Point{200, 200};
    const Rect rect = handle_rect(handle, style, scaler);
    CHECK(rect.w == rect.h);
    CHECK(rect.w >= 2);
    CHECK(rect.w <= 2 * std::max(scaler.px(style.dot), 1));
    CHECK(centre_of(rect).x == 200);
  }
}

void test_a_selected_handle_is_drawn_in_the_selected_colour() {
  ViewportHandle handles[2];
  handles[0].at = Point{100, 100};
  handles[1].at = Point{200, 100};
  handles[1].selected = true;
  Recorder recorder;
  draw(kRegion, handles, 2, Point{-1000, -1000}, recorder);
  const ViewportPalette palette;
  CHECK(recorder.count_with(palette.dot) == 1);
  CHECK(recorder.count_with(palette.dot_selected) == 1);
}

// ---------------------------------------------------------------------------------------------
// Hit test order
// ---------------------------------------------------------------------------------------------

void test_what_is_on_top_is_what_a_click_hits() {
  ViewportHandle handles[1];
  // A handle projected right under the gizmo's X ball: the ball is drawn later, so it wins.
  handles[0].at = centre_of(axis_ball(kRegion, ViewAxis::kX, default_viewport_style(), Scaler(1.0f)));
  const Point x_ball = handles[0].at;
  ViewportHit found = hit(kRegion, x_ball, handles, 1, Point{-1000, -1000});
  CHECK(found.part == ViewportPart::kAxis);
  CHECK(found.axis == ViewAxis::kX);

  // Away from the gizmo the same handle is hit as a handle.
  handles[0].at = Point{120, 160};
  found = hit(kRegion, Point{120, 160}, handles, 1, Point{-1000, -1000});
  CHECK(found.part == ViewportPart::kHandle);
  CHECK(found.handle == 0);

  // The cursor sits above the handles too.
  found = hit(kRegion, Point{120, 160}, handles, 1, Point{120, 160});
  CHECK(found.part == ViewportPart::kCursor);

  // The header, the empty image, and outside.
  CHECK(hit(kRegion, Point{200, 10}, nullptr, 0, Point{-1000, -1000}).part ==
        ViewportPart::kHeader);
  CHECK(hit(kRegion, Point{50, 200}, nullptr, 0, Point{-1000, -1000}).part ==
        ViewportPart::kImage);
  CHECK(!hit(kRegion, Point{-1, 10}, nullptr, 0, Point{-1000, -1000}).valid());
  CHECK(!hit(kRegion, Point{401, 10}, nullptr, 0, Point{-1000, -1000}).valid());
}

void test_a_hidden_handle_is_not_clickable() {
  ViewportHandle handle;
  handle.at = Point{120, 160};
  handle.hidden = true;
  CHECK(hit(kRegion, Point{120, 160}, &handle, 1, Point{-1000, -1000}).part ==
        ViewportPart::kImage);
}

// ---------------------------------------------------------------------------------------------
// Draw
// ---------------------------------------------------------------------------------------------

void test_the_overlay_draws_its_parts_and_stays_inside() {
  ViewportHandle handles[3];
  handles[0].at = Point{100, 100};
  handles[1].at = Point{150, 120};
  handles[2].at = Point{200, 160};
  Recorder recorder;
  const ViewportDraw drawn = draw(kRegion, handles, 3, Point{120, 140}, recorder, &g_font);

  CHECK(drawn.gizmo);
  CHECK(drawn.balls == 3);
  CHECK(drawn.handles == 3);
  CHECK(drawn.culled == 0);
  CHECK(drawn.glyphs > 0);
  CHECK(drawn.dropped == 0);
  CHECK(recorder.count() > 10);
  for (std::uint32_t index = 0; index < recorder.count(); ++index) {
    CHECK(inside(recorder.item(index).rect, kRegion));
    CHECK(recorder.item(index).layer == 0);  // EditorKind::kViewport
  }

  // Without a font there is chrome and no text.
  Recorder chrome_only;
  const ViewportDraw bare = draw(kRegion, handles, 3, Point{120, 140}, chrome_only);
  CHECK(bare.glyphs == 0);
  CHECK(chrome_only.count() > 5);
}

void test_the_labels_sit_where_they_belong() {
  Recorder recorder;
  draw(kRegion, nullptr, 0, Point{-1000, -1000}, recorder, &g_font);
  const ViewportStyle& style = default_viewport_style();
  const Scaler scaler(1.0f);
  const Rect header = header_rect(kRegion, style, scaler);
  const Rect image = image_rect(kRegion, style, scaler);
  const std::int32_t padding = scaler.px(style.padding);

  // The mode text starts at the left edge of the header, the engine label ends at its right edge:
  // "Object Mode" on one side and "Solid" on the other is what makes the strip readable at a glance.
  std::int32_t leftmost = -1;
  std::int32_t rightmost = -1;
  std::int32_t in_header = 0;
  for (std::uint32_t index = 0; index < recorder.count(); ++index) {
    const Item& item = recorder.item(index);
    if (item.atlas == 0 || item.source.empty()) continue;
    if (item.rect.y < header.y || item.rect.y >= header.bottom()) continue;
    ++in_header;
    if (leftmost < 0 || item.rect.x < leftmost) leftmost = item.rect.x;
    rightmost = std::max(rightmost, item.rect.right());
  }
  CHECK(in_header > 5);
  CHECK(leftmost >= header.x + padding);
  CHECK(leftmost <= header.x + padding + 2);
  CHECK(rightmost <= header.right() - padding);
  CHECK(rightmost >= header.right() - padding - 3);

  // The view name is inside the image, at its bottom-left.
  std::int32_t view_bottom = -1;
  std::int32_t view_left = -1;
  for (std::uint32_t index = 0; index < recorder.count(); ++index) {
    const Item& item = recorder.item(index);
    if (item.atlas == 0 || item.source.empty()) continue;
    if (item.rect.y < image.y || item.rect.bottom() > image.bottom()) continue;
    view_bottom = std::max(view_bottom, item.rect.bottom());
    if (view_left < 0 || item.rect.x < view_left) view_left = item.rect.x;
  }
  CHECK(view_bottom > 0);
  CHECK(view_bottom <= image.bottom() - padding);
  CHECK(view_left >= image.x + padding);
}

void test_the_rubber_band_is_a_frame_inside_the_picture() {
  Recorder recorder;
  const Scaler scaler(1.0f);
  const Rect picture{100, 60, 200, 140};
  const Rgba amber = ViewportPalette{}.band;

  // A band in the middle of the picture: four edges, each one pixel wide at 100 %, and all of them
  // inside the picture - an overlay that paints over the panel next door is an overlay that moved.
  const Rect band{140, 90, 80, 50};
  CHECK(draw_marquee(band, picture, scaler, amber, recorder.list) == 4);
  CHECK(recorder.count() == 4);
  for (std::uint32_t index = 0; index < recorder.count(); ++index) {
    const Item& item = recorder.item(index);
    CHECK(item.color == amber);
    CHECK(contains(picture, item.rect));
  }
  // The edges are the band's edges: the top one starts at the band's corner and is the band's width
  // wide; the left one is the band's height tall.
  const Item* top = nullptr;
  const Item* left = nullptr;
  for (std::uint32_t index = 0; index < recorder.count(); ++index) {
    const Item& item = recorder.item(index);
    if (item.rect.w == band.w && item.rect.y == band.y) top = &item;
    if (item.rect.h == band.h && item.rect.x == band.x) left = &item;
  }
  CHECK(top != nullptr);
  CHECK(left != nullptr);
  if (top != nullptr) CHECK(top->rect.x == band.x);
  if (left != nullptr) CHECK(left->rect.y == band.y);

  // A band that hangs over the left and top edges is clipped to the picture: it asks about the picture,
  // and the pixels of the panel are not part of the question.
  Recorder clipped;
  const Rect spilled{-40, 10, 200, 100};
  CHECK(draw_marquee(spilled, picture, scaler, amber, clipped.list) == 4);
  for (std::uint32_t index = 0; index < clipped.count(); ++index) {
    CHECK(contains(picture, clipped.item(index).rect));
  }
  CHECK(clipped.item(0).rect.x == picture.x);  // the top edge starts where the picture starts

  // A band that misses the picture costs nothing, and says so.
  Recorder outside;
  const Rect away{picture.right() + 20, picture.y, 30, 30};
  CHECK(draw_marquee(away, picture, scaler, amber, outside.list) == 0);
  CHECK(outside.count() == 0);

  // At 200 % an edge is two pixels - the band is a line of the interface, and the interface scales.
  Recorder doubled;
  const Scaler two(2.0f);
  CHECK(draw_marquee(band, picture, two, amber, doubled.list) == 4);
  CHECK(doubled.item(0).rect.h >= 2);
}

void test_the_adjust_panel_hangs_in_the_bottom_left_corner() {
  // The panel is the *other* corner: the tool popup asks which tool you want next and sits top-left, the
  // adjust panel says what the thing you just did was and sits bottom-left, where Blender puts it. Two
  // boxes in one corner would be two boxes on top of each other the moment both are open.
  const char* rows[4] = {"Adjust Last Operation", "X  0.250", "Y  -1.000", "Z  0.000"};
  const Rect region{40, 20, 320, 240};
  const Rect image = image_rect(region, default_viewport_style(), Scaler(1.0f));
  Recorder recorder;
  const RedoPanelDraw drawn =
      draw_redo_panel(region, rows, 4, default_viewport_style(), Scaler(1.0f), ViewportPalette{}, nullptr,
                      recorder.list);
  CHECK(drawn.drawn);
  CHECK(drawn.rows == 4);
  CHECK(drawn.dropped == 0);
  // Its bottom edge is at the picture's bottom edge (minus half a padding of air), not its top.
  const std::int32_t bottom = static_cast<std::int32_t>(drawn.y + drawn.height);
  CHECK(bottom <= image.bottom());
  CHECK(bottom > image.bottom() - 8);
  CHECK(static_cast<std::int32_t>(drawn.y) > image.y + image.h / 2);
  // Half a padding of air from the left edge - inside the picture, hard against the corner it belongs to.
  CHECK(static_cast<std::int32_t>(drawn.x) >= image.x);
  CHECK(static_cast<std::int32_t>(drawn.x) <= image.x + 8);
  for (std::uint32_t index = 0; index < recorder.count(); ++index) {
    CHECK(contains(image, recorder.item(index).rect));
  }

  // Without a font the box is still drawn - a panel without numbers is still a panel, and the frame does
  // not fail over a missing font (the same rule the rest of the shell follows).
  CHECK(recorder.count() >= 2);  // the fill and the frame line

  // A region too short to hold a row lists none and draws nothing, instead of a box with no content.
  Recorder tiny;
  const RedoPanelDraw small = draw_redo_panel(Rect{40, 20, 60, 20}, rows, 4, default_viewport_style(),
                                              Scaler(1.0f), ViewportPalette{}, nullptr, tiny.list);
  CHECK(!small.drawn);
  CHECK(small.rows == 0);
  CHECK(tiny.count() == 0);

  // No rows, no panel.
  Recorder nothing;
  CHECK(!draw_redo_panel(region, nullptr, 0, default_viewport_style(), Scaler(1.0f), ViewportPalette{},
                         nullptr, nothing.list)
             .drawn);
}

void test_a_full_display_list_is_counted() {
  constexpr std::uint32_t kTiny = 6;
  Item items[kTiny]{};
  ItemId ids[kTiny]{};
  DisplayList list(items, ids, kTiny);
  ViewportHandle handles[8];
  for (std::uint32_t index = 0; index < 8; ++index) {
    handles[index].at = Point{static_cast<std::int32_t>(60 + index * 20), 150};
  }
  const ViewportDraw drawn =
      draw_viewport(kRegion, labels(), g_axes, handles, 8, Point{120, 140}, default_viewport_style(),
                    Scaler(1.0f), ViewportPalette{}, &g_font, list);
  CHECK(list.size() == kTiny);
  CHECK(drawn.dropped > 0);
}

void test_every_scale_keeps_the_overlay_inside_the_region() {
  ViewportHandle handles[6];
  for (std::uint32_t index = 0; index < 6; ++index) {
    handles[index].at = Point{static_cast<std::int32_t>(80 + index * 30), 140};
    handles[index].selected = index % 2 == 0;
  }
  for (float scale : {0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f, 2.5f}) {
    const Scaler scaler(scale);
    // A region in device pixels that matches the scale, so the layout has room at every step.
    const Rect region{0, 0, static_cast<std::int32_t>(400 * scale),
                      static_cast<std::int32_t>(300 * scale)};
    const Point cursor{region.w / 2, region.h / 2};
    Recorder recorder;
    const ViewportDraw drawn = draw(region, handles, 6, cursor, recorder, &g_font, scaler);
    CHECK(drawn.balls == 3);
    for (std::uint32_t index = 0; index < recorder.count(); ++index) {
      CHECK(inside(recorder.item(index).rect, region));
    }
    // The gizmo's hit boxes are where the gizmo was drawn.
    for (std::uint32_t axis = 0; axis < 3; ++axis) {
      const Rect ball = axis_ball(region, static_cast<ViewAxis>(axis), default_viewport_style(),
                                  scaler);
      const ViewportHit found =
          hit_test(region, centre_of(ball), g_axes, handles, 6, cursor, default_viewport_style(),
                   scaler);
      CHECK(found.part == ViewportPart::kAxis);
      CHECK(found.axis == static_cast<ViewAxis>(axis));
    }
    // And the cursor is where it was put.
    const Rect box = cursor_rect(region, cursor, default_viewport_style(), scaler);
    CHECK(hit_test(region, centre_of(box), g_axes, handles, 6, cursor, default_viewport_style(),
                   scaler)
              .part == ViewportPart::kCursor);
  }
}

void run_all() {
  test_the_header_and_the_image_share_the_region();
  test_the_image_rect_is_the_region_under_the_header();
  test_the_metrics_scale();
  test_the_balls_sit_on_their_orbit_and_do_not_touch();
  test_the_gizmo_stays_inside_the_image_and_out_of_the_header();
  test_a_hidden_axis_is_not_drawn_and_not_hit();
  test_the_cursor_is_clamped_and_never_lost();
  test_a_click_on_the_cursor_is_the_cursor();
  test_a_handle_is_culled_by_its_centre();
  test_the_draw_culls_and_keeps_counting();
  test_a_handle_never_shrinks_below_two_pixels();
  test_a_selected_handle_is_drawn_in_the_selected_colour();
  test_what_is_on_top_is_what_a_click_hits();
  test_a_hidden_handle_is_not_clickable();
  test_the_overlay_draws_its_parts_and_stays_inside();
  test_a_full_display_list_is_counted();
  test_the_rubber_band_is_a_frame_inside_the_picture();
  test_the_adjust_panel_hangs_in_the_bottom_left_corner();
  test_the_labels_sit_where_they_belong();
  test_every_scale_keeps_the_overlay_inside_the_region();
}

}  // namespace

int main() {
  std::printf("shell viewport overlay\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
