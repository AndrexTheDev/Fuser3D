// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "application.h"

#include "sculper/theme_tokens.h"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace sculper::app {
namespace {

using sculper::shell::Item;
using sculper::shell::ItemId;
using sculper::shell::Rgba;
using sculper::shell::Rect;
using sculper::shell::Scaler;
using sculper::shell::editors::Area;
using sculper::shell::editors::EditorKind;
using sculper::shell::editors::Layout;
using sculper::shell::editors::Palette;
using sculper::shell::editors::PlacedArea;
using sculper::shell::editors::layout_areas;

/// The smallest window that can hold three editors. Below this the layout would start dropping
/// headers and sidebars, and a "window" that is all chrome is a failure the user should read, not
/// discover by resizing.
constexpr std::int32_t kMinWidth = 640;
constexpr std::int32_t kMinHeight = 400;

/// The chrome: a top bar with the menu row, a status bar, and three editors between them. Logical
/// units, so the same numbers hold at every scale.
constexpr float kTopBar = 28.0f;
constexpr float kStatusBar = 22.0f;
constexpr float kOutlinerWidth = 280.0f;
constexpr float kPropertiesWidth = 320.0f;

consteval Rgba rgba(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255) {
  return Rgba{r, g, b, a};
}

/// A theme colour or a fallback. The fallback is not "we do not care": it is what the shell looked
/// like before a theme existed, and a missing token is a drift finding the self-check reports
/// separately - so the frame still renders and the picture still means something.
Rgba theme_colour(const sculper::theme::ThemeView& view, const char* path, Rgba fallback) {
  std::array<std::uint8_t, 4> value{};
  if (!view.ok() || !view.colour(path, &value)) return fallback;
  return Rgba{value[0], value[1], value[2], value[3]};
}

}  // namespace

bool Application::open(const ApplicationSettings& settings, std::string* reason) {
  close();
  settings_ = settings;

  if (settings_.scale < sculper::shell::kMinUserScale ||
      settings_.scale > sculper::shell::kMaxUserScale) {
    if (reason != nullptr) {
      *reason = "scale " + std::to_string(settings_.scale) + " is outside the range the shell draws (" +
                std::to_string(sculper::shell::kMinUserScale) + " to " +
                std::to_string(sculper::shell::kMaxUserScale) + ")";
    }
    return false;
  }
  if (settings_.width < kMinWidth || settings_.height < kMinHeight) {
    if (reason != nullptr) {
      *reason = "a window of " + std::to_string(settings_.width) + "x" +
                std::to_string(settings_.height) + " is smaller than the " + std::to_string(kMinWidth) +
                "x" + std::to_string(kMinHeight) + " three editors need";
    }
    return false;
  }

  // The theme is optional in the sense that the shell has colours without one, and mandatory in the
  // sense that a theme *that was asked for and does not read* is an error, not a fallback.
  if (!settings_.theme_path.empty()) {
    std::string error;
    if (!sculper::theme::read_theme_file(settings_.theme_path, &theme_bytes_, &error)) {
      if (reason != nullptr) *reason = "theme: " + error;
      theme_bytes_.clear();
      return false;
    }
    const sculper::theme::ThemeView view =
        sculper::theme::ThemeView::read(theme_bytes_, sculper::theme::kThemeName);
    if (!view.ok()) {
      if (reason != nullptr) {
        *reason = "theme " + settings_.theme_path + ": " +
                  std::string(sculper::theme::verdict_name(view.verdict()));
      }
      theme_bytes_.clear();
      return false;
    }
    theme_name_ = std::string(view.identity().name);
    load_palette();
  } else {
    theme_name_.clear();
    palette_ = Palette{};
    background_ = rgba(12, 13, 15);
  }

  surface_ = sculper::shell::Surface(settings_.width, settings_.height);
  frame_index_ = 0;

  // Storage sized once. A frame that allocates is a frame that can fail at 60 Hz, and the display
  // list's `dropped()` is the number that says whether the size was enough.
  items_.assign(4096, Item{});
  ids_.assign(4096, sculper::shell::kNoItem);
  list_ = sculper::shell::DisplayList(items_.data(), ids_.data(),
                                      static_cast<std::uint32_t>(items_.size()));
  quads_.assign(sculper::shell::Plan::kMaxQuads, sculper::shell::Quad{});
  batch_storage_.assign(sculper::shell::Plan::kMaxBatches, sculper::shell::Batch{});
  if (!plan_.bind(quads_.data(), static_cast<std::uint32_t>(quads_.size()),
                  batch_storage_.data(), static_cast<std::uint32_t>(batch_storage_.size()))) {
    if (reason != nullptr) *reason = "the frame storage could not be bound";
    close();
    return false;
  }

  return resize(settings_.width, settings_.height, reason);
}

void Application::close() {
  surface_ = sculper::shell::Surface();
  layout_.clear();
  theme_bytes_.clear();
  theme_name_.clear();
  items_.clear();
  ids_.clear();
  quads_.clear();
  batch_storage_.clear();
  list_ = sculper::shell::DisplayList(nullptr, nullptr, 0);
  frame_index_ = 0;
  last_ = FrameReport{};
}

void Application::load_palette() {
  const sculper::theme::ThemeView view =
      sculper::theme::ThemeView::read(theme_bytes_, sculper::theme::kThemeName);
  palette_.panel = theme_colour(view, "tui.panel_back", Rgba{26, 28, 31, 255});
  palette_.header = theme_colour(view, "tui.panel_header", Rgba{33, 36, 41, 255});
  palette_.chrome = theme_colour(view, "tui.editor_border", Rgba{44, 48, 54, 255});
  palette_.separator = theme_colour(view, "tui.wcol_list_item.outline", Rgba{12, 13, 15, 255});
  background_ = theme_colour(view, "space_view3d.back", Rgba{12, 13, 15, 255});
}

bool Application::resize(std::int32_t width, std::int32_t height, std::string* reason) {
  if (!is_open()) {
    if (reason != nullptr) *reason = "the application is not open";
    return false;
  }
  if (width < kMinWidth || height < kMinHeight) {
    if (reason != nullptr) {
      *reason = "a window of " + std::to_string(width) + "x" + std::to_string(height) +
                " is smaller than the " + std::to_string(kMinWidth) + "x" + std::to_string(kMinHeight) +
                " three editors need";
    }
    return false;
  }

  const Scaler scaler(settings_.scale);
  const float content_top = kTopBar;
  const float content_height =
      static_cast<float>(height) / settings_.scale - kTopBar - kStatusBar;
  const float content_width = static_cast<float>(width) / settings_.scale;
  const float middle_width = content_width - kOutlinerWidth - kPropertiesWidth;

  std::array<Area, 3> areas{};
  areas[0].kind = EditorKind::kOutliner;
  areas[0].logical = sculper::shell::RectF{0.0f, content_top, kOutlinerWidth, content_height};
  areas[1].kind = EditorKind::kViewport;
  areas[1].logical = sculper::shell::RectF{kOutlinerWidth, content_top, middle_width, content_height};
  areas[2].kind = EditorKind::kProperties;
  areas[2].logical = sculper::shell::RectF{kOutlinerWidth + middle_width, content_top,
                                           kPropertiesWidth, content_height};

  Layout fresh;
  const std::uint32_t placed = layout_areas(areas.data(), static_cast<std::uint32_t>(areas.size()),
                                            scaler, &fresh);
  if (placed != areas.size()) {
    if (reason != nullptr) *reason = "the layout placed " + std::to_string(placed) + " of 3 editors";
    return false;
  }
  for (std::uint32_t index = 0; index < fresh.size(); ++index) {
    if (fresh.at(index).degenerate) {
      if (reason != nullptr) {
        *reason = std::string("the editor ") + sculper::shell::editors::name(fresh.at(index).kind) +
                  " has no room at this size";
      }
      return false;
    }
  }

  layout_ = fresh;
  settings_.width = width;
  settings_.height = height;
  surface_ = sculper::shell::Surface(width, height);
  frame_index_ = 0;  // a new size is a new picture; the frame counter starts again with it
  return true;
}

void Application::compose_display_list() {
  // The list is rebuilt rather than retained across frames, and that is a deliberate exception to the
  // renderer's retained-list design: the editors have no state of their own yet (no scroll, no
  // selection), so there is nothing to keep an id for - and a retained list of items that never
  // change would only hide that. The moment the first widget keeps state, this becomes an update pass
  // and the ids start to matter.
  list_.reset();

  const Scaler scaler(settings_.scale);
  const Rect window = surface_.bounds();

  // The chrome: a top bar and a status bar, then the editors between them.
  Item top_bar;
  top_bar.rect = scaler.rect(0.0f, 0.0f, static_cast<float>(settings_.width) / settings_.scale, kTopBar);
  top_bar.color = palette_.header;
  top_bar.layer = 1;
  list_.add(top_bar);

  Item status_bar;
  status_bar.rect = scaler.rect(0.0f, static_cast<float>(settings_.height) / settings_.scale - kStatusBar,
                                static_cast<float>(settings_.width) / settings_.scale, kStatusBar);
  status_bar.color = palette_.header;
  status_bar.layer = 1;
  list_.add(status_bar);

  // The editors: the panel, its header, its hairline, and the content ground. This is the layout's
  // own draw pass, so the picture and the hit test cannot disagree about where a panel is.
  sculper::shell::editors::draw_layout(layout_, palette_, list_);

  // The frame-time overlay, when it is on: a small block in the corner with the numbers a developer
  // reads. It is drawn as a shape here and gets text when the atlas lands.
  if (settings_.overlay) {
    Item overlay;
    overlay.rect = scaler.rect(static_cast<float>(settings_.width) / settings_.scale - 120.0f, kTopBar + 8.0f,
                               112.0f, 40.0f);
    overlay.color = palette_.separator;
    overlay.radius = static_cast<std::uint16_t>(scaler.px(3.0f));
    overlay.layer = 3;
    list_.add(overlay);
  }

  (void)window;
}

FrameReport Application::render() {
  FrameReport report;
  if (!is_open()) return report;

  compose_display_list();

  damage_.clear();
  damage_.add_full(surface_.bounds());

  plan_.reset();
  sculper::shell::build(list_, damage_, surface_.bounds(), plan_);

  sculper::shell::PaintSink sink(surface_, background_);
  sculper::shell::submit(plan_, surface_.bounds(), true, sink);
  const sculper::shell::PaintStats& paint = sink.stats();

  report.frame = frame_index_;
  report.items = list_.size();
  report.items_dropped = list_.dropped();
  report.batches = paint.batches;
  report.quads = paint.quads;
  report.quads_refused = paint.refused;
  report.pixels = paint.pixels;
  report.damage_permille = damage_.coverage_permille(surface_.bounds());
  report.hash = surface_.hash();
  report.areas = layout_.size();

  last_ = report;
  ++frame_index_;
  return report;
}

bool Application::write_ppm(const std::string& path, std::string* error) const {
  return surface_.write_ppm(path, error);
}

}  // namespace sculper::app
