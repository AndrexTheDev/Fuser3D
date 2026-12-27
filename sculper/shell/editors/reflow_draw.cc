// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "reflow_draw.h"

#include <algorithm>
#include <cmath>

namespace sculper::shell::editors {
namespace {

using shell::DisplayList;
using shell::Item;
using shell::kNoItem;
using shell::Rgba;
using shell::Rect;
using shell::RectF;
using shell::Scaler;

/// The chrome table. Values in logical units at 100 %: Blender 5.2's headers are 26 px (22 for the
/// timeline, whose header only holds playback), toolbars and the N-panel are 24 and 28.
constexpr Metrics kTable[kEditorCount] = {
    {.header = 26.0f, .toolbar = 24.0f, .sidebar = 0.0f, .separator = 0.4f, .corner = 4.0f,
     .min_main_w = 24.0f, .min_main_h = 16.0f, .toolbar_collapses = true,
     .sidebar_collapses = false},
    {.header = 26.0f, .toolbar = 0.0f, .sidebar = 0.0f, .separator = 0.4f, .corner = 4.0f,
     .min_main_w = 40.0f, .min_main_h = 24.0f, .toolbar_collapses = false,
     .sidebar_collapses = false},
    {.header = 28.0f, .toolbar = 0.0f, .sidebar = 0.0f, .separator = 0.4f, .corner = 4.0f,
     .min_main_w = 40.0f, .min_main_h = 24.0f, .toolbar_collapses = false,
     .sidebar_collapses = false},
    {.header = 26.0f, .toolbar = 24.0f, .sidebar = 28.0f, .separator = 0.4f, .corner = 4.0f,
     .min_main_w = 32.0f, .min_main_h = 24.0f, .toolbar_collapses = true,
     .sidebar_collapses = true},
    {.header = 22.0f, .toolbar = 0.0f, .sidebar = 0.0f, .separator = 0.4f, .corner = 4.0f,
     .min_main_w = 24.0f, .min_main_h = 16.0f, .toolbar_collapses = false,
     .sidebar_collapses = false},
};

const char* const kNames[kEditorCount] = {"Viewport", "Outliner", "Properties", "Nodes", "Timeline"};

/// Rounds a positive pixel count into a uint16, clamping instead of wrapping.
std::uint16_t to_radius(std::int32_t pixels) {
  return static_cast<std::uint16_t>(std::clamp(pixels, 0, 65535));
}

/// Fixed-point scroll (1/64 unit) to whole pixels without going through a float division twice.
std::int32_t fixed_to_px(std::int32_t fixed, const Scaler& scaler) {
  return scaler.px(static_cast<float>(fixed) / static_cast<float>(kScrollPerUnit));
}

bool same_rect(const Rect& left, const Rect& right) { return left == right; }

bool same_region(const Region& left, const Region& right) {
  return left.present == right.present && same_rect(left.rect, right.rect);
}

bool same_area(const PlacedArea& left, const PlacedArea& right) {
  return left.kind == right.kind && same_rect(left.outer, right.outer) &&
         same_region(left.header, right.header) && same_region(left.separator, right.separator) &&
         same_region(left.toolbar, right.toolbar) && same_region(left.sidebar, right.sidebar) &&
         same_region(left.main, right.main) && left.line_height == right.line_height &&
         left.scroll == right.scroll && left.radius == right.radius &&
         left.sidebar_dropped == right.sidebar_dropped &&
         left.toolbar_dropped == right.toolbar_dropped && left.degenerate == right.degenerate;
}

}  // namespace

const Metrics& metrics(EditorKind kind) {
  const auto index = static_cast<std::uint32_t>(kind);
  return kTable[index < kEditorCount ? index : 0];
}

const char* name(EditorKind kind) {
  const auto index = static_cast<std::uint32_t>(kind);
  return kNames[index < kEditorCount ? index : 0];
}

// ---------------------------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------------------------

void Layout::clear() {
  for (std::uint32_t index = 0; index < size_; ++index) areas_[index] = PlacedArea{};
  size_ = 0;
  dropped_ = 0;
}

bool Layout::add(const PlacedArea& placed) {
  if (size_ >= kMaxAreas) {
    ++dropped_;
    return false;
  }
  areas_[size_++] = placed;
  return true;
}

const PlacedArea* Layout::find(EditorKind kind) const {
  for (std::uint32_t index = 0; index < size_; ++index) {
    if (areas_[index].kind == kind) return &areas_[index];
  }
  return nullptr;
}

Rect Layout::bounds() const {
  if (size_ == 0) return Rect{};
  Rect box = areas_[0].outer;
  for (std::uint32_t index = 1; index < size_; ++index) box = unite(box, areas_[index].outer);
  return box;
}

bool Layout::operator==(const Layout& other) const {
  if (size_ != other.size_) return false;
  for (std::uint32_t index = 0; index < size_; ++index) {
    if (!same_area(areas_[index], other.areas_[index])) return false;
  }
  return true;
}

namespace {

/// One area: outer rectangle from the logical one, then header, hairline, the two side strips and the
/// content region that is left over.
PlacedArea place(const Area& area, const Scaler& scaler) {
  const Metrics& spec = metrics(area.kind);
  PlacedArea placed;
  placed.kind = area.kind;
  placed.outer = scaler.rect_min1(area.logical);
  placed.line_height = scaler.line_height(kTextAscent, kTextDescent, kTextGap);
  placed.radius = to_radius(scaler.px(spec.corner));
  placed.scroll = fixed_to_px(std::max(area.scroll, 0), scaler);

  const Rect outer = placed.outer;
  if (outer.empty()) return placed;  // nothing to divide; every region stays absent

  // The header keeps its height (clamped to the area) and the hairline is inside it, so the content
  // region starts exactly where the header ends - one subtraction, no accumulated rounding.
  std::int32_t header_h = spec.header > 0.0f ? scaler.px_min1(spec.header) : 0;
  header_h = std::min(header_h, outer.h);
  if (header_h > 0) {
    placed.header = Region{Rect{outer.x, outer.y, outer.w, header_h}, true};
    const std::int32_t separator_h = std::min(std::max(scaler.px_min1(spec.separator), 1), header_h);
    placed.separator =
        Region{Rect{outer.x, outer.y + header_h - separator_h, outer.w, separator_h}, true};
  }

  const std::int32_t content_y = outer.y + header_h;
  const std::int32_t content_h = outer.h - header_h;

  bool toolbar_on = spec.toolbar > 0.0f;
  bool sidebar_on = spec.sidebar > 0.0f;
  const std::int32_t toolbar_w = toolbar_on ? scaler.px_min1(spec.toolbar) : 0;
  const std::int32_t sidebar_w = sidebar_on ? scaler.px_min1(spec.sidebar) : 0;
  const std::int32_t min_w = scaler.px_min1(spec.min_main_w);
  const std::int32_t min_h = scaler.px_min1(spec.min_main_h);

  const auto fits = [&]() {
    const std::int32_t free_w =
        outer.w - (toolbar_on ? toolbar_w : 0) - (sidebar_on ? sidebar_w : 0);
    return free_w >= min_w && content_h >= min_h;
  };

  // Sidebar first, then toolbar: parameters can be hidden behind a toggle, a viewport cannot be
  // oriented without its toolbar.
  if (!fits() && sidebar_on && spec.sidebar_collapses) {
    sidebar_on = false;
    placed.sidebar_dropped = true;
  }
  if (!fits() && toolbar_on && spec.toolbar_collapses) {
    toolbar_on = false;
    placed.toolbar_dropped = true;
  }
  placed.degenerate = !fits();

  if (toolbar_on) {
    placed.toolbar = Region{Rect{outer.x, content_y, toolbar_w, content_h}, true};
  }
  if (sidebar_on) {
    placed.sidebar = Region{Rect{outer.right() - sidebar_w, content_y, sidebar_w, content_h}, true};
  }

  // The content region is what is left between the strips. Its edges come from the outer rectangle
  // and the two strips, so `toolbar + main + sidebar` is the outer width exactly - no seam, no
  // overlap, at every scale. A region that would be negative is empty instead: a rectangle with a
  // negative width is a rectangle that will be subtracted from a damage region someplace else.
  const std::int32_t main_x = outer.x + (toolbar_on ? toolbar_w : 0);
  const std::int32_t main_right = outer.right() - (sidebar_on ? sidebar_w : 0);
  const std::int32_t main_w = std::max(main_right - main_x, 0);
  const std::int32_t main_h = std::max(content_h, 0);
  if (main_w > 0 && main_h > 0) {
    placed.main = Region{Rect{main_x, content_y, main_w, main_h}, true};
  } else {
    placed.main = Region{Rect{main_x, content_y, 0, 0}, false};
  }
  return placed;
}

}  // namespace

std::uint32_t layout_areas(const Area* areas, std::uint32_t count, const Scaler& scaler,
                           Layout* out) {
  if (out == nullptr) return 0;
  out->clear();
  if (areas == nullptr) return 0;
  for (std::uint32_t index = 0; index < count; ++index) {
    if (!out->add(place(areas[index], scaler))) break;  // the rest is counted in dropped()
  }
  return out->size();
}

// ---------------------------------------------------------------------------------------------
// Scroll
// ---------------------------------------------------------------------------------------------

std::int32_t scroll_px(std::int32_t scroll, const Scaler& scaler) {
  return fixed_to_px(std::max(scroll, 0), scaler);
}

std::int32_t max_scroll(std::int32_t content_px, std::int32_t view_px, const Scaler& scaler) {
  const std::int32_t hidden = content_px - view_px;
  if (hidden <= 0) return 0;
  // In double: the product is a pixel count times 64, and a float has 24 bits of mantissa - a
  // 500 000-pixel content height would round in the last bit and make the last scroll step
  // unreachable.
  const double fixed = static_cast<double>(hidden) * static_cast<double>(kScrollPerUnit) /
                       static_cast<double>(scaler.factor());
  return static_cast<std::int32_t>(std::llround(fixed));
}

std::int32_t clamp_scroll(std::int32_t scroll, std::int32_t content_px, std::int32_t view_px,
                          const Scaler& scaler) {
  const std::int32_t upper = max_scroll(content_px, view_px, scaler);
  return std::clamp(scroll, 0, upper);
}

std::int32_t scroll_to_show(std::int32_t scroll, const RectF& item, std::int32_t view_px,
                            const Scaler& scaler) {
  if (view_px <= 0) return 0;
  const std::int32_t top = scroll_px(scroll, scaler);
  const std::int32_t item_top = scaler.px(item.y);
  const std::int32_t item_bottom = scaler.px(item.y + item.h);
  const std::int32_t item_h = std::max(item_bottom - item_top, 0);

  std::int32_t wanted = top;
  if (item_h >= view_px) {
    // Taller than the viewport: align to the top. Aligning to the bottom would scroll a list of
    // paragraphs to the end of every one of them as the user walks through with the arrow keys.
    wanted = item_top;
  } else if (item_top < top) {
    wanted = item_top;
  } else if (item_bottom > top + view_px) {
    wanted = item_bottom - view_px;
  } else {
    return scroll;  // already visible: a scroll that moves nothing must be a no-op
  }
  wanted = std::max(wanted, 0);
  // Round the offset *up*: rounding down would leave the item's last pixel outside the viewport,
  // which is exactly the off-by-one that makes "the caret is visible" a lie.
  const double fixed = std::ceil(static_cast<double>(wanted) * static_cast<double>(kScrollPerUnit) /
                                 static_cast<double>(scaler.factor()));
  if (fixed <= 0.0) return 0;
  return static_cast<std::int32_t>(fixed);
}

// ---------------------------------------------------------------------------------------------
// Relayout
// ---------------------------------------------------------------------------------------------

Relayout::Relayout(const Rect& surface) : surface_(surface) {}

Change Relayout::run(const Area* areas, std::uint32_t count, const Scaler& scaler, Layout* out,
                     Damage* damage) {
  Layout next;
  layout_areas(areas, count, scaler, &next);

  Change change;
  change.scale_changed = first_ || scaler.factor() != scale_;
  change.geometry_changed = change.scale_changed || next != current_;

  // Walk the union of both layouts: an area that was removed leaves stale pixels exactly like one
  // that moved, and it is the case nobody remembers - the split that closed over a viewport.
  const std::uint32_t both = std::max(next.size(), current_.size());
  for (std::uint32_t index = 0; index < both; ++index) {
    const PlacedArea* now = index < next.size() ? &next.at(index) : nullptr;
    const PlacedArea* before = index < current_.size() ? &current_.at(index) : nullptr;

    if (now != nullptr) {
      if (now->sidebar_dropped) ++change.dropped_chrome;
      if (now->toolbar_dropped) ++change.dropped_chrome;
      if (now->degenerate) ++change.degenerate;
    }

    const bool gone = now == nullptr;
    const bool fresh = before == nullptr;
    const bool outer_differs =
        gone || fresh || before->kind != now->kind || !same_rect(before->outer, now->outer);
    if (outer_differs) {
      ++change.moved;
    } else if (!same_area(*before, *now)) {
      ++change.relaid;
    }

    if (damage == nullptr || !change.any()) continue;
    if (change.scale_changed) continue;  // one full-surface rectangle is added below
    if (outer_differs) {
      // Both the where-it-was and the where-it-is: for a removed area that is its old rectangle.
      damage->add(unite(fresh ? Rect{} : before->outer, gone ? Rect{} : now->outer));
    } else if (!same_area(*before, *now)) {
      damage->add(now->outer);  // the regions changed inside their own rectangle
    }
  }
  if (damage != nullptr && change.scale_changed) {
    // New text size means new glyph rasters and a repacked atlas: the old pixels are worthless,
    // and repainting "the rectangles that moved" would leave text in the previous size behind.
    damage->add_full(surface_);
  }

  current_ = next;
  scale_ = scaler.factor();
  first_ = false;
  if (out != nullptr) *out = current_;
  return change;
}

// ---------------------------------------------------------------------------------------------
// Draw
// ---------------------------------------------------------------------------------------------

std::uint32_t draw_editor(const PlacedArea& area, const Palette& palette, DisplayList& list) {
  if (area.outer.empty()) return 0;
  std::uint32_t added = 0;
  const auto push = [&](const Rect& rect, const Rgba& colour, std::uint16_t radius) {
    if (rect.empty()) return;
    Item item;
    item.rect = rect;
    item.color = colour;
    item.radius = radius;
    item.layer = static_cast<std::uint16_t>(area.kind);
    if (list.add(item) != kNoItem) ++added;
  };

  // The panel is the background for everything inside it; the header and the strips sit on top.
  push(area.outer, palette.panel, area.radius);
  if (area.header.present) push(area.header.rect, palette.header, 0);
  if (area.separator.present) push(area.separator.rect, palette.separator, 0);
  if (area.toolbar.present) push(area.toolbar.rect, palette.chrome, 0);
  if (area.sidebar.present) push(area.sidebar.rect, palette.chrome, 0);
  return added;
}

std::uint32_t draw_layout(const Layout& layout, const Palette& palette, DisplayList& list) {
  std::uint32_t added = 0;
  for (std::uint32_t index = 0; index < layout.size(); ++index) {
    added += draw_editor(layout.at(index), palette, list);
  }
  return added;
}

}  // namespace sculper::shell::editors
