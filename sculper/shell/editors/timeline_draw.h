// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The timeline's draw code: a ruler, a column of channels and the keys on the frame grid.
//
// The fifth and last of the editor codes, and the second with a camera - but a different kind of
// one. The node editor's camera is a free pan-and-zoom over a plane; the timeline's is **one
// dimension of time**, and everything here follows from time being the thing that must not lie.
//
//  * **Frame to pixel is one function, and its inverse is tested.** `frame_to_x()` places a frame,
//    `x_to_frame()` reads one back, `frame_at()` rounds to the nearest whole frame - because there
//    is no such thing as frame 12.4 in a scene, and a playhead that stops between two frames is a
//    playhead whose position the renderer cannot reproduce. The test checks the round trip, the
//    rounding (12.5 is 13, 12.4 is 12), and that a frame never lands outside the track area it was
//    drawn in.
//
//  * **Ticks are chosen, not divided.** The step is the first of 1, 2, 5, 10, 25, 50, 100, 250,
//    500, 1000 ... whose spacing is at least `min_tick_spacing` device pixels. Dividing the visible
//    range into a fixed number of ticks gives round numbers at one zoom and 37s at the next; a
//    ladder of steps gives round numbers at every zoom, which is why every DAW ships one. Labels
//    are only drawn where they fit - a ruler of overlapping numbers is not a ruler.
//
//  * **The name column is a column, and rows share their edges.** Like the outliner: row *n*'s
//    bottom border is row *n+1*'s top, and the keys sit in the track area to the right of the
//    column, so a channel name never overlaps a keyframe.
//
//  * **A key is at least two pixels, and its centre is its frame.** At 1 px per frame a key is a
//    hairline that grows with the zoom; at 200 px per frame it is a small square. What does not
//    change is that the *centre* of the square is the frame, so the test can ask "is this key on
//    frame 24" and get an answer that holds at every zoom.
//
//  * **The playhead is on top of everything.** It is the one thing a user grabs in a timeline
//    without looking, so it is drawn last, it is clamped into the track area, and the hit test
//    takes it before keys, rows and the ruler - a click two pixels from a key and two pixels from
//    the playhead is a click on the playhead.
//
// Everything is arithmetic over caller-owned storage: no allocation, no clock, no font file.

#pragma once

#include <cstdint>

#include "../renderer.h"
#include "../scaling.h"

namespace sculper::shell::text {
class Font;
}

namespace sculper::shell::editors {

/// What a channel is: what the editor draws in its row, and what the caller keys.
enum class ChannelKind : std::uint8_t { kTransform = 0, kValue, kColor, kShapeKey, kCount };

const char* channel_kind_name(ChannelKind kind);

/// One key. The frame is the only thing that decides where it goes - not an index, not a time in
/// seconds: a scene is a frame grid, and a key belongs to a frame.
struct Keyframe {
  float frame = 0.0f;
  bool selected = false;
};

/// One channel (a row). The keys are the caller's array and must outlive the call.
struct TimelineChannel {
  const char* name = "";
  ChannelKind kind = ChannelKind::kValue;
  const Keyframe* keys = nullptr;
  std::uint32_t key_count = 0;
  bool locked = false;
  bool hidden = false;
};

/// The camera: where the track area starts and how wide a frame is. `first_frame` is the frame at
/// the left edge of the track area, `px_per_frame` its width in logical units at 100 %.
struct TimelineView {
  float first_frame = 0.0f;
  float px_per_frame = 8.0f;
  std::uint32_t first_row = 0;  ///< vertical scroll, in rows
};

/// Logical units at 100 %, like every other editor's metrics.
struct TimelineStyle {
  float row_height = 22.0f;
  float ruler_height = 24.0f;
  float name_width = 150.0f;      ///< the channel-name column
  float key_size = 7.0f;
  float min_key_size = 3.0f;       ///< device pixels; a key never rounds away
  float playhead_width = 2.0f;
  float major_tick = 0.6f;         ///< ruler ticks, in logical units
  float min_tick_spacing = 56.0f;  ///< device pixels between two labelled ticks
  float label_gap = 6.0f;
  float hairline = 0.4f;
  float padding = 6.0f;
};

const TimelineStyle& default_timeline_style();

struct TimelinePalette {
  Rgba background{32, 34, 38};
  Rgba ruler{40, 43, 48};
  Rgba name_column{36, 39, 44};
  Rgba text{214, 217, 222};
  Rgba text_dim{138, 143, 150};
  Rgba row{44, 47, 52};
  Rgba row_alternate{40, 43, 48};
  Rgba row_selected{64, 70, 80};
  Rgba tick{96, 101, 108};
  Rgba tick_major{150, 156, 164};
  Rgba key{220, 224, 230};
  Rgba key_selected{255, 190, 60};
  Rgba key_locked{120, 124, 130};
  Rgba playhead{230, 80, 70};
};

// ---------------------------------------------------------------------------------------------
// Geometry - the numbers the draw and the hit test share
// ---------------------------------------------------------------------------------------------

/// The track area: everything right of the name column, below the ruler.
Rect track_rect(const Rect& region, const TimelineStyle& style, const Scaler& scaler);

/// The channel-name column: left of the track area, below the ruler.
Rect name_column_rect(const Rect& region, const TimelineStyle& style, const Scaler& scaler);

/// The ruler strip across the whole region (empty when the region is too flat for one).
Rect ruler_rect(const Rect& region, const TimelineStyle& style, const Scaler& scaler);

/// A frame's x on screen. The only place that knows `first_frame` and `px_per_frame` - and the
/// style is a parameter because the track area's left edge is the name column's width.
std::int32_t frame_to_x(float frame, const Rect& region, const TimelineStyle& style,
                        const TimelineView& view, const Scaler& scaler);

/// The frame under an x - fractional, so a drag can be rounded with `frame_at`.
float x_to_frame(std::int32_t x, const Rect& region, const TimelineStyle& style,
                 const TimelineView& view, const Scaler& scaler);

/// The nearest whole frame under an x, never below zero: a scene has no frame -3.
std::int32_t frame_at(std::int32_t x, const Rect& region, const TimelineStyle& style,
                      const TimelineView& view, const Scaler& scaler);

/// The step between two labelled ticks: the first of 1, 2, 5, 10, 25, 50, 100, 250, 500, 1000 ...
/// whose spacing is at least `min_tick_spacing` device pixels. Always a positive power-of-ten
/// multiple of 1, 2 or 5 - the numbers a person reads without counting.
std::int32_t tick_step(const TimelineView& view, const TimelineStyle& style, const Scaler& scaler);

/// How many rows fit below the ruler.
std::uint32_t visible_row_count(const Rect& region, const TimelineStyle& style, const Scaler& scaler);

/// The row at `index` (relative to the first visible one), or an empty rectangle when the row is
/// scrolled out of view.
Rect row_rect(std::uint32_t index, const Rect& region, const TimelineView& view,
              const TimelineStyle& style, const Scaler& scaler);

/// The centre of a key's square: the frame's x, the row's middle.
Point key_centre(float frame, std::uint32_t row, const Rect& region, const TimelineView& view,
                 const TimelineStyle& style, const Scaler& scaler);

/// A key's square, with its size floor. Empty when the key is not on screen.
Rect key_rect(float frame, std::uint32_t row, const Rect& region, const TimelineView& view,
              const TimelineStyle& style, const Scaler& scaler);

/// Whether a key is drawn: inside the track area, in a visible row, in a channel that is not hidden.
bool key_visible(float frame, std::uint32_t row, const Rect& region, const TimelineView& view,
                 const TimelineStyle& style, const Scaler& scaler);

/// The x of the playhead, clamped into the track area: a playhead dragged past the edge is still the
/// playhead, and it is still on a whole frame.
std::int32_t playhead_x(float frame, const Rect& region, const TimelineView& view,
                        const TimelineStyle& style, const Scaler& scaler);

/// The playhead's grab strip: `playhead_width` wide, clamped like the line itself.
Rect playhead_rect(float frame, const Rect& region, const TimelineView& view, const TimelineStyle& style,
                   const Scaler& scaler);

enum class TimelinePart : std::uint8_t {
  kNone = 0,
  kRuler,
  kName,
  kTrack,
  kKey,
  kPlayhead,
  kCount,
};

const char* timeline_part_name(TimelinePart part);

/// What is under a device point.
struct TimelineHit {
  TimelinePart part = TimelinePart::kNone;
  std::uint32_t row = 0;  ///< row index relative to the first visible row
  std::uint32_t key = 0;  ///< index into the channel's key array

  bool valid() const { return part != TimelinePart::kNone; }
};

/// The playhead beats a key, a key beats its row, a row beats the ruler and the ruler beats nothing.
/// Rows are laid out top to bottom, so a key is hit in the row it was drawn in.
TimelineHit timeline_hit_test(const Rect& region, const Point& point,
                              const TimelineChannel* channels, std::uint32_t channel_count,
                              float playhead, const TimelineView& view, const TimelineStyle& style,
                              const Scaler& scaler);

/// What one pass drew.
struct TimelineDraw {
  std::uint32_t rows = 0;         ///< rows drawn
  std::uint32_t rows_culled = 0;  ///< rows below the visible window
  std::uint32_t channels_hidden = 0;
  std::uint32_t keys = 0;
  std::uint32_t keys_culled = 0;
  std::uint32_t ticks = 0;
  std::uint32_t labels = 0;
  std::uint32_t glyphs = 0;
  std::uint32_t dropped = 0;  ///< items the display list refused
  bool playhead = false;      ///< whether the playhead was drawn
};

/// Draws the timeline into `region` (the editor's content region from `reflow_draw.h`). `font` may
/// be null: the ruler, the rows and the keys are drawn either way, the text is not.
TimelineDraw draw_timeline(const Rect& region, const TimelineChannel* channels,
                           std::uint32_t channel_count, float playhead, const TimelineView& view,
                           const TimelineStyle& style, const Scaler& scaler,
                           const TimelinePalette& palette, const text::Font* font,
                           DisplayList& list);

}  // namespace sculper::shell::editors
