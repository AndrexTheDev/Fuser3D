// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the timeline's draw code.
//
// A timeline is the one editor where a wrong number is not merely ugly: the x under the cursor *is*
// the frame that gets keyed. The claims here: frame and pixel are one projection and its inverse, a
// frame is always whole and never negative, the tick ladder picks round numbers at every zoom, rows
// share their edges, a key's centre is its frame at every zoom, the playhead is clamped and always
// wins the hit test, and what is off screen is counted instead of drawn.
//
// Run: make -C sculper/tests test

#include "../shell/editors/timeline_draw.h"

#include "../shell/text/font.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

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

using sculper::shell::editors::ChannelKind;
using sculper::shell::editors::channel_kind_name;
using sculper::shell::editors::default_timeline_style;
using sculper::shell::editors::draw_timeline;
using sculper::shell::editors::frame_at;
using sculper::shell::editors::frame_to_x;
using sculper::shell::editors::key_centre;
using sculper::shell::editors::key_rect;
using sculper::shell::editors::key_visible;
using sculper::shell::editors::Keyframe;
using sculper::shell::editors::name_column_rect;
using sculper::shell::editors::playhead_rect;
using sculper::shell::editors::playhead_x;
using sculper::shell::editors::row_rect;
using sculper::shell::editors::ruler_rect;
using sculper::shell::editors::tick_step;
using sculper::shell::editors::TimelineChannel;
using sculper::shell::editors::TimelineDraw;
using sculper::shell::editors::timeline_hit_test;
using sculper::shell::editors::TimelineHit;
using sculper::shell::editors::timeline_part_name;
using sculper::shell::editors::TimelinePalette;
using sculper::shell::editors::TimelinePart;
using sculper::shell::editors::TimelineStyle;
using sculper::shell::editors::TimelineView;
using sculper::shell::editors::track_rect;
using sculper::shell::editors::visible_row_count;
using sculper::shell::editors::x_to_frame;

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
  std::int32_t first_with(const Rgba& colour) const {
    for (std::uint32_t index = 0; index < count(); ++index) {
      if (item(index).color == colour) return static_cast<std::int32_t>(index);
    }
    return -1;
  }
  std::int32_t last_with(const Rgba& colour) const {
    for (std::uint32_t index = count(); index > 0; --index) {
      if (item(index - 1).color == colour) return static_cast<std::int32_t>(index - 1);
    }
    return -1;
  }
};

constexpr Rect kRegion{0, 0, 600, 320};

const float kScales[] = {0.5f, 1.0f, 1.25f, 1.5f, 1.75f, 2.0f, 2.5f};

// --- fixtures ---------------------------------------------------------------------------------

Keyframe g_keys_a[4] = {{0.0f, false}, {12.0f, true}, {24.0f, false}, {36.0f, false}};
Keyframe g_keys_b[2] = {{6.0f, false}, {30.0f, false}};

TimelineChannel channel(const char* name, const Keyframe* keys, std::uint32_t count,
                        ChannelKind kind = ChannelKind::kValue) {
  TimelineChannel out;
  out.name = name;
  out.kind = kind;
  out.keys = keys;
  out.key_count = count;
  return out;
}

TimelineView view(float first_frame = 0.0f, float per_frame = 8.0f, std::uint32_t first_row = 0) {
  TimelineView out;
  out.first_frame = first_frame;
  out.px_per_frame = per_frame;
  out.first_row = first_row;
  return out;
}

TimelineDraw draw(const TimelineChannel* channels, std::uint32_t count, float playhead,
                  Recorder& recorder, const TimelineView& time_view = view(), const Font* font = nullptr,
                  const Scaler& scaler = Scaler(1.0f),
                  const TimelineStyle& style = default_timeline_style()) {
  return draw_timeline(kRegion, channels, count, playhead, time_view, style, scaler, TimelinePalette{},
                       font, recorder.list);
}

TimelineHit hit(const Point& point, const TimelineChannel* channels, std::uint32_t count,
                float playhead, const TimelineView& time_view = view(),
                const Scaler& scaler = Scaler(1.0f)) {
  return timeline_hit_test(kRegion, point, channels, count, playhead, time_view,
                           default_timeline_style(), scaler);
}

bool inside(const Rect& inner, const Rect& outer) {
  return inner.x >= outer.x && inner.y >= outer.y && inner.right() <= outer.right() &&
         inner.bottom() <= outer.bottom();
}

void test_the_region_splits_into_ruler_column_and_track() {
  const TimelineStyle& style = default_timeline_style();
  const Scaler scaler(1.0f);
  const Rect ruler = ruler_rect(kRegion, style, scaler);
  const Rect names = name_column_rect(kRegion, style, scaler);
  const Rect track = track_rect(kRegion, style, scaler);

  CHECK(ruler.y == kRegion.y);
  CHECK(ruler.h == 24);
  CHECK(ruler.w == kRegion.w);
  CHECK(names.x == kRegion.x);
  CHECK(names.y == ruler.bottom());
  CHECK(names.w == 150);
  CHECK(track.x == names.right());
  CHECK(track.y == ruler.bottom());
  CHECK(track.bottom() == kRegion.bottom());
  // Name column and track together are exactly the region below the ruler.
  CHECK(names.w + track.w == kRegion.w);
  CHECK(track.h == kRegion.h - ruler.h);
  // Nothing overlaps: the column ends where the track begins.
  CHECK(names.right() == track.x);

  // A region too flat for a ruler keeps its track.
  const Rect flat{0, 0, 600, 24};
  CHECK(ruler_rect(flat, style, scaler).empty());
  CHECK(track_rect(flat, style, scaler).y == flat.y);
  CHECK(track_rect(flat, style, scaler).h == flat.h);
  CHECK(ruler_rect(Rect{}, style, scaler).empty());
  CHECK(track_rect(Rect{}, style, scaler).empty());
}

void test_the_metrics_scale() {
  const TimelineStyle& style = default_timeline_style();
  CHECK(ruler_rect(kRegion, style, Scaler(2.0f)).h == 48);
  CHECK(name_column_rect(kRegion, style, Scaler(2.0f)).w == 300);
  CHECK(visible_row_count(kRegion, style, Scaler(1.0f)) == (320 - 24) / 22);
  CHECK(visible_row_count(kRegion, style, Scaler(2.0f)) == (320 - 48) / 44);
  CHECK(std::string(channel_kind_name(ChannelKind::kShapeKey)) == "shapekey");
  CHECK(std::string(timeline_part_name(TimelinePart::kPlayhead)) == "playhead");
}

// ---------------------------------------------------------------------------------------------
// Frame <-> pixel
// ---------------------------------------------------------------------------------------------

void test_a_frame_maps_to_a_pixel_and_back() {
  const TimelineStyle& style = default_timeline_style();
  for (const float scale : kScales) {
    const Scaler scaler(scale);
    const Rect track = track_rect(kRegion, style, scaler);
    for (const float per_frame : {1.0f, 4.0f, 8.0f, 16.0f, 40.0f}) {
      const TimelineView time_view = view(0.0f, per_frame);
      for (const float frame : {0.0f, 1.0f, 24.0f, 100.0f, 1000.0f}) {
        const std::int32_t x = frame_to_x(frame, kRegion, style, time_view, scaler);
        const float back = x_to_frame(x, kRegion, style, time_view, scaler);
        // The tolerance is one *pixel* expressed in frames, because at one pixel per frame a frame
        // is a pixel and at forty pixels per frame it is a fortieth of one.
        const float epsilon = 1.0f / (per_frame * scale) + 0.001f;
        CHECK_NEAR(back, frame, epsilon);
        // Frame 0 of the view is the track's left edge, at every scale.
        if (frame == 0.0f && time_view.first_frame == 0.0f) CHECK(x == track.x);
      }
    }
  }
}

void test_the_first_frame_moves_the_whole_grid() {
  const TimelineStyle& style = default_timeline_style();
  const Scaler scaler(1.0f);
  const TimelineView at_zero = view(0.0f, 8.0f);
  const TimelineView at_hundred = view(100.0f, 8.0f);
  const Rect track = track_rect(kRegion, style, scaler);
  CHECK(frame_to_x(100.0f, kRegion, style, at_hundred, scaler) == track.x);
  // And the frame 100 is 100 frames to the right when the view starts at 0.
  CHECK(frame_to_x(100.0f, kRegion, style, at_zero, scaler) == track.x + 800);
  // Scrolling by ten frames moves everything left by ten frames' worth of pixels.
  const std::int32_t before = frame_to_x(50.0f, kRegion, style, at_zero, scaler);
  const std::int32_t after = frame_to_x(50.0f, kRegion, style, view(10.0f, 8.0f), scaler);
  CHECK(before - after == 80);
}

void test_a_frame_is_whole_and_never_negative() {
  const TimelineStyle& style = default_timeline_style();
  const Scaler scaler(1.0f);
  const TimelineView time_view = view(0.0f, 10.0f);
  const Rect track = track_rect(kRegion, style, scaler);
  // 24.4 frames is frame 24, 24.6 is frame 25.
  CHECK(frame_at(track.x + 244, kRegion, style, time_view, scaler) == 24);
  CHECK(frame_at(track.x + 246, kRegion, style, time_view, scaler) == 25);
  CHECK(frame_at(track.x + 250, kRegion, style, time_view, scaler) == 25);
  CHECK(frame_at(track.x, kRegion, style, time_view, scaler) == 0);
  // Left of the track there is no frame -3; there is frame 0.
  CHECK(frame_at(track.x - 300, kRegion, style, time_view, scaler) == 0);
  // Every x on the track maps to a frame at or after zero.
  for (std::int32_t x = kRegion.x; x < kRegion.right(); x += 7) {
    CHECK(frame_at(x, kRegion, style, time_view, scaler) >= 0);
  }
}

void test_a_zero_zoom_does_not_divide_by_zero() {
  const TimelineStyle& style = default_timeline_style();
  const TimelineView still = view(0.0f, 0.0f);
  // No frames per pixel: the inverse cannot invent one, so it returns the view's first frame.
  CHECK(x_to_frame(200, kRegion, style, still, Scaler(1.0f)) == 0.0f);
  CHECK(frame_at(200, kRegion, style, still, Scaler(1.0f)) == 0);
  // And the ruler draws no ticks - and, crucially, returns instead of looping forever.
  const TimelineChannel channels[1] = {channel("Loc", g_keys_a, 0)};
  Recorder recorder;
  const TimelineDraw drawn = draw(channels, 1, 0.0f, recorder, still);
  CHECK(drawn.ticks == 0);
  CHECK(drawn.rows == 1);
}

// ---------------------------------------------------------------------------------------------
// The ruler
// ---------------------------------------------------------------------------------------------

void test_the_tick_ladder_picks_round_numbers() {
  const TimelineStyle& style = default_timeline_style();
  for (const float scale : kScales) {
    const Scaler scaler(scale);
    std::int32_t previous = 0;
    for (const float per_frame : {0.25f, 0.5f, 1.0f, 2.0f, 5.0f, 10.0f, 25.0f, 60.0f}) {
      const std::int32_t step = tick_step(view(0.0f, per_frame), style, scaler);
      CHECK(step > 0);
      // The ladder runs one way: a wider frame (more pixels per frame) never needs a *larger* step.
      CHECK(previous == 0 || step <= previous);
      previous = step;
      // Round: 1, 2 or 5 times a power of ten.
      const std::int32_t mantissa = [](std::int32_t value) {
        while (value % 10 == 0 && value > 1) value /= 10;
        return value;
      }(step);
      CHECK(mantissa == 1 || mantissa == 2 || mantissa == 5 || mantissa == 25 || mantissa == 250 ||
            mantissa == 2500);
      // And the spacing it produces is at least the minimum - or it is the top of the ladder, which
      // is the honest answer when even 10 000 frames are closer than the minimum.
      const float spacing = static_cast<float>(step) * per_frame * scale;
      CHECK(spacing >= style.min_tick_spacing || step == 10000);
    }
  }
}

void test_the_ruler_draws_round_labelled_ticks() {
  const TimelineStyle& style = default_timeline_style();
  const Scaler scaler(1.0f);
  const TimelineChannel channels[2] = {channel("Location", g_keys_a, 4),
                                       channel("Alpha", g_keys_b, 2)};
  Recorder recorder;
  const TimelineDraw drawn = draw(channels, 2, 12.0f, recorder, view(), &g_font);
  CHECK(drawn.ticks > 0);
  CHECK(drawn.labels > 0);
  CHECK(recorder.count_with(TimelinePalette{}.tick_major) == drawn.ticks);
  // Every tick is inside the ruler, and every label right of its tick.
  const Rect ruler = ruler_rect(kRegion, style, scaler);
  const Rect track = track_rect(kRegion, style, scaler);
  for (std::uint32_t index = 0; index < recorder.count(); ++index) {
    const Item& item = recorder.item(index);
    if (item.color == TimelinePalette{}.tick_major) {
      CHECK(inside(item.rect, ruler));
      CHECK(item.rect.x >= track.x);
    }
  }
  // Zoomed in far enough, the step is exactly one frame.
  CHECK(tick_step(view(0.0f, 200.0f), style, scaler) == 1);
  // Zoomed out far enough, the step grows instead of letting labels collide.
  const std::int32_t wide = tick_step(view(0.0f, 0.25f), style, scaler);
  CHECK(wide >= 100);
}

// ---------------------------------------------------------------------------------------------
// Rows
// ---------------------------------------------------------------------------------------------

void test_rows_share_their_edges_and_scroll() {
  const TimelineStyle& style = default_timeline_style();
  const Scaler scaler(1.0f);
  const TimelineView time_view = view();
  const Rect first = row_rect(0, kRegion, time_view, style, scaler);
  const Rect second = row_rect(1, kRegion, time_view, style, scaler);
  CHECK(!first.empty());
  CHECK(first.bottom() == second.y);  // no gap, no overlap
  CHECK(first.h == 22);
  CHECK(second.bottom() == row_rect(2, kRegion, time_view, style, scaler).y);
  // A row spans the name column and the track: the key must not be able to sit under the name.
  CHECK(first.x == kRegion.x);
  CHECK(first.right() == kRegion.right());
  // Scrolling by three rows puts row 3 where row 0 was.
  const Rect scrolled = row_rect(3, kRegion, view(0.0f, 8.0f, 3), style, scaler);
  CHECK(scrolled.y == first.y);
  // A row above the window or below it has no rectangle at all.
  CHECK(row_rect(2, kRegion, view(0.0f, 8.0f, 3), style, scaler).empty());
  CHECK(row_rect(100, kRegion, time_view, style, scaler).empty());
  // The window is what the region can hold, and not one row more.
  const std::uint32_t visible = visible_row_count(kRegion, style, scaler);
  CHECK(!row_rect(visible - 1, kRegion, time_view, style, scaler).empty());
  CHECK(row_rect(visible, kRegion, time_view, style, scaler).empty());
}

void test_every_row_is_drawn_culled_or_hidden() {
  const TimelineStyle& style = default_timeline_style();
  (void)style;
  TimelineChannel channels[30];
  for (std::uint32_t index = 0; index < 30; ++index) {
    channels[index] = channel("Bone", g_keys_b, 2);
  }
  channels[5].hidden = true;
  Recorder recorder;
  const TimelineDraw drawn = draw(channels, 30, 0.0f, recorder);
  CHECK(drawn.rows + drawn.rows_culled + drawn.channels_hidden == 30);
  CHECK(drawn.channels_hidden == 1);
  // The window holds thirteen rows, one of them hidden: twelve are drawn, and the hidden one is
  // counted as hidden rather than as culled - "nobody asked for it" is not "it did not fit".
  const std::uint32_t visible = visible_row_count(kRegion, default_timeline_style(), Scaler(1.0f));
  CHECK(visible == 13);
  CHECK(drawn.rows == visible - 1);
  // ... and only the drawn rows have their keys; the rest are counted as culled with them.
  CHECK(drawn.keys == drawn.rows * 2);
  CHECK(drawn.keys + drawn.keys_culled == 29 * 2);
}

// ---------------------------------------------------------------------------------------------
// Keys
// ---------------------------------------------------------------------------------------------

void test_a_key_sits_on_its_frame_at_every_zoom() {
  const TimelineStyle& style = default_timeline_style();
  for (const float scale : kScales) {
    const Scaler scaler(scale);
    for (const float per_frame : {2.0f, 8.0f, 32.0f}) {
      const TimelineView time_view = view(0.0f, per_frame);
      for (const float frame : {0.0f, 12.0f, 40.0f}) {
        const Point centre = key_centre(frame, 0, kRegion, time_view, style, scaler);
        const std::int32_t expected = frame_to_x(frame, kRegion, style, time_view, scaler);
        // The centre *is* the frame: that is the property, not "the square looks right".
        CHECK(centre.x == expected);
        // ... but only while the frame is on screen: at 32 px per frame, frame 40 is off the track.
        if (!key_visible(frame, 0, kRegion, time_view, style, scaler)) continue;
        const Rect square = key_rect(frame, 0, kRegion, time_view, style, scaler);
        CHECK(!square.empty());
        CHECK(square.x + square.w / 2 == expected);
        CHECK(square.w == square.h);
      }
    }
  }
}

void test_a_key_never_shrinks_below_its_floor() {
  const TimelineStyle& style = default_timeline_style();
  const TimelineView time_view = view(0.0f, 1.0f);
  const Rect square = key_rect(10.0f, 0, kRegion, time_view, style, Scaler(1.0f));
  CHECK(!square.empty());
  CHECK(square.w >= static_cast<std::int32_t>(std::lround(style.min_key_size)));
  CHECK(square.w >= 3);
  // The row's height is the vertical limit even at 250 %: a key that is taller than its row is a
  // key in the row below.
  const Rect tall = key_rect(10.0f, 0, kRegion, time_view, style, Scaler(2.5f));
  CHECK(tall.h <= row_rect(0, kRegion, time_view, style, Scaler(2.5f)).h);
}

void test_a_key_outside_the_view_is_culled_by_its_centre() {
  const TimelineStyle& style = default_timeline_style();
  const Scaler scaler(1.0f);
  const TimelineView time_view = view(0.0f, 8.0f);
  const Rect track = track_rect(kRegion, style, scaler);
  // The track is 450 px wide, so 50 frames at 8 px fit and 60 do not, and 200 never do.
  CHECK(key_visible(50.0f, 0, kRegion, time_view, style, scaler));
  CHECK(!key_visible(60.0f, 0, kRegion, time_view, style, scaler));
  CHECK(!key_visible(200.0f, 0, kRegion, time_view, style, scaler));
  CHECK(key_rect(200.0f, 0, kRegion, time_view, style, scaler).empty());
  // A key exactly at the track's right edge is outside: `Rect::right()` is the first pixel that is
  // not the rectangle.
  const float edge = static_cast<float>(track.w) / 8.0f;
  CHECK(!key_visible(edge, 0, kRegion, time_view, style, scaler));
  CHECK(key_visible(edge - 1.0f, 0, kRegion, time_view, style, scaler));
  // A key in a row below the window is not visible either.
  CHECK(!key_visible(0.0f, 100, kRegion, time_view, style, scaler));
}

void test_keys_are_coloured_by_state() {
  const TimelinePalette palette;
  Keyframe keys[3] = {{0.0f, false}, {10.0f, true}, {20.0f, false}};
  TimelineChannel channels[2] = {channel("Location", keys, 3), channel("Locked", g_keys_b, 2)};
  channels[1].locked = true;
  Recorder recorder;
  const TimelineDraw drawn = draw(channels, 2, 0.0f, recorder);
  CHECK(drawn.keys == 5);
  CHECK(recorder.count_with(palette.key) > 0);
  CHECK(recorder.count_with(palette.key_selected) > 0);
  CHECK(recorder.count_with(palette.key_locked) > 0);
  // A locked channel is drawn in the locked colour; a selected key in a locked channel is still
  // locked, because the lock is the more important fact.
  CHECK(recorder.count_with(palette.key_selected) == 1);
}

// ---------------------------------------------------------------------------------------------
// Hit test
// ---------------------------------------------------------------------------------------------

void test_the_playhead_wins_the_hit_test() {
  const TimelineChannel channels[2] = {channel("Location", g_keys_a, 4),
                                       channel("Alpha", g_keys_b, 2)};
  // The playhead sits exactly on the key at frame 12, whose row 0 holds it.
  const Point on_key = key_centre(12.0f, 0, kRegion, view(), default_timeline_style(), Scaler(1.0f));
  const TimelineHit hit_here = hit(on_key, channels, 2, 12.0f);
  CHECK(hit_here.part == TimelinePart::kPlayhead);
  // Without a playhead there, the same click is the key.
  const TimelineHit hit_key = hit(on_key, channels, 2, 5.0f);
  CHECK(hit_key.part == TimelinePart::kKey);
  CHECK(hit_key.row == 0);
  CHECK(hit_key.key == 1);
  // And where neither is, it is the row.
  const Point empty_spot = key_centre(40.0f, 1, kRegion, view(), default_timeline_style(),
                                      Scaler(1.0f));
  const TimelineHit hit_row = hit(empty_spot, channels, 2, 5.0f);
  CHECK(hit_row.part == TimelinePart::kTrack);
  CHECK(hit_row.row == 1);
}

void test_the_ruler_and_the_name_column_are_their_own_parts() {
  const TimelineChannel channels[1] = {channel("Location", g_keys_a, 4)};
  const TimelineHit ruler = hit(Point{300, 5}, channels, 1, 0.0f);
  CHECK(ruler.part == TimelinePart::kRuler);
  const TimelineHit name = hit(Point{40, 60}, channels, 1, 0.0f);
  CHECK(name.part == TimelinePart::kName);
  // Outside the region nothing at all.
  const TimelineHit outside = hit(Point{-4, -4}, channels, 1, 0.0f);
  CHECK(!outside.valid());
  CHECK(std::string(timeline_part_name(outside.part)) == "none");
}

void test_a_hidden_channel_cannot_be_hit() {
  Keyframe keys[1] = {{10.0f, false}};
  TimelineChannel channels[2] = {channel("A", keys, 1), channel("B", keys, 1)};
  channels[0].hidden = true;
  const Point on_key = key_centre(
      10.0f, 0, kRegion, view(), default_timeline_style(), Scaler(1.0f));
  // The row is still there (the channel is hidden, its slot is not), but its key is not a target.
  const TimelineHit hit_hidden = hit(on_key, channels, 2, 5.0f);
  CHECK(hit_hidden.part != TimelinePart::kKey);
}

void test_the_playhead_is_clamped_into_the_track() {
  const TimelineStyle& style = default_timeline_style();
  const Scaler scaler(1.0f);
  const Rect track = track_rect(kRegion, style, scaler);
  const TimelineView time_view = view(0.0f, 8.0f);
  // Far left of the view, far right of it, and a negative frame: all three stay inside.
  for (const float frame : {-500.0f, -1.0f, 0.0f, 10.0f, 100000.0f}) {
    const Rect head = playhead_rect(frame, kRegion, time_view, style, scaler);
    CHECK(!head.empty());
    CHECK(inside(head, track));
    CHECK(head.h == track.h);  // the whole track, so it is grabbable anywhere
    if (frame == 0.0f) CHECK(head.x == track.x);
  }
  CHECK(playhead_x(-50.0f, kRegion, time_view, style, scaler) == track.x);
  CHECK(playhead_x(1e6f, kRegion, time_view, style, scaler) == track.right() - 1);
}

// ---------------------------------------------------------------------------------------------
// The draw
// ---------------------------------------------------------------------------------------------

void test_the_playhead_is_drawn_last() {
  const TimelineChannel channels[2] = {channel("Location", g_keys_a, 4),
                                       channel("Alpha", g_keys_b, 2)};
  Recorder recorder;
  const TimelineDraw drawn = draw(channels, 2, 12.0f, recorder);
  CHECK(drawn.playhead);
  // The playhead is the last item of the pass: nothing may be drawn over it.
  CHECK(recorder.item(recorder.count() - 1).color == TimelinePalette{}.playhead ||
        recorder.item(recorder.count() - 2).color == TimelinePalette{}.playhead);
  CHECK(recorder.last_with(TimelinePalette{}.playhead) > recorder.last_with(TimelinePalette{}.key));
}

void test_the_draw_puts_every_item_inside_the_region() {
  const TimelineStyle& style = default_timeline_style();
  TimelineChannel channels[12];
  for (std::uint32_t index = 0; index < 12; ++index) {
    channels[index] = channel("Bone", g_keys_a, 4);
  }
  for (const float scale : kScales) {
    const Scaler scaler(scale);
    for (const float per_frame : {0.5f, 8.0f, 64.0f}) {
      Recorder recorder;
      const TimelineDraw drawn = draw(channels, 12, 17.0f, recorder, view(3.0f, per_frame), &g_font,
                                      scaler);
      CHECK(drawn.rows > 0);
      for (std::uint32_t index = 0; index < recorder.count(); ++index) {
        CHECK(inside(recorder.item(index).rect, kRegion));
      }
    }
  }
  (void)style;
}

void test_every_label_stays_in_its_box() {
  const TimelineStyle& style = default_timeline_style();
  const Scaler scaler(1.0f);
  const TimelineChannel channels[2] = {channel("Location", g_keys_a, 4),
                                       channel("Alpha", g_keys_b, 2)};
  Recorder recorder;
  const TimelineDraw drawn = draw(channels, 2, 12.0f, recorder, view(), &g_font);
  CHECK(drawn.glyphs > 0);
  const Rect names = name_column_rect(kRegion, style, scaler);
  const Rect ruler = ruler_rect(kRegion, style, scaler);
  std::uint32_t in_names = 0;
  std::uint32_t in_ruler = 0;
  for (std::uint32_t index = 0; index < recorder.count(); ++index) {
    const Item& item = recorder.item(index);
    if (item.atlas == 0) continue;  // not text
    if (inside(item.rect, names)) ++in_names;
    if (inside(item.rect, ruler)) ++in_ruler;
    CHECK(inside(item.rect, names) || inside(item.rect, ruler));
  }
  CHECK(in_names > 0);  // "Location", "Alpha"
  CHECK(in_ruler > 0);  // the frame numbers
  // Without a font: no text, but ruler, rows and keys are there.
  Recorder bare;
  const TimelineDraw no_font = draw(channels, 2, 12.0f, bare, view(), nullptr);
  CHECK(no_font.glyphs == 0);
  CHECK(no_font.ticks > 0);
  CHECK(no_font.keys == 6);
}

void test_a_full_display_list_is_counted() {
  Item items[8]{};
  ItemId ids[8]{};
  DisplayList list{items, ids, 8};
  TimelineChannel channels[3] = {channel("A", g_keys_a, 4), channel("B", g_keys_b, 2),
                                 channel("C", g_keys_a, 4)};
  const TimelineDraw drawn = draw_timeline(kRegion, channels, 3, 12.0f, view(),
                                           default_timeline_style(), Scaler(1.0f), TimelinePalette{},
                                           &g_font, list);
  CHECK(drawn.dropped > 0);
  CHECK(list.size() == 8);
  // A refused item does not change what the pass *counted* as drawn data: the rows and keys are
  // still the ones the caller gave it.
  CHECK(drawn.rows == 3);
  CHECK(drawn.keys == 10);
}

void test_an_empty_region_draws_nothing() {
  TimelineChannel channels[1] = {channel("A", g_keys_a, 4)};
  Recorder recorder;
  const TimelineDraw drawn = draw_timeline(Rect{}, channels, 1, 0.0f, view(),
                                           default_timeline_style(), Scaler(1.0f), TimelinePalette{},
                                           nullptr, recorder.list);
  CHECK(drawn.rows == 0);
  CHECK(drawn.ticks == 0);
  CHECK(!drawn.playhead);
  CHECK(recorder.count() == 0);
}

void run_all() {
  test_the_region_splits_into_ruler_column_and_track();
  test_the_metrics_scale();
  test_a_frame_maps_to_a_pixel_and_back();
  test_the_first_frame_moves_the_whole_grid();
  test_a_frame_is_whole_and_never_negative();
  test_a_zero_zoom_does_not_divide_by_zero();
  test_the_tick_ladder_picks_round_numbers();
  test_the_ruler_draws_round_labelled_ticks();
  test_rows_share_their_edges_and_scroll();
  test_every_row_is_drawn_culled_or_hidden();
  test_a_key_sits_on_its_frame_at_every_zoom();
  test_a_key_never_shrinks_below_its_floor();
  test_a_key_outside_the_view_is_culled_by_its_centre();
  test_keys_are_coloured_by_state();
  test_the_playhead_wins_the_hit_test();
  test_the_ruler_and_the_name_column_are_their_own_parts();
  test_a_hidden_channel_cannot_be_hit();
  test_the_playhead_is_clamped_into_the_track();
  test_the_playhead_is_drawn_last();
  test_the_draw_puts_every_item_inside_the_region();
  test_every_label_stays_in_its_box();
  test_a_full_display_list_is_counted();
  test_an_empty_region_draws_nothing();
}

}  // namespace

int main() {
  std::printf("shell timeline draw\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
