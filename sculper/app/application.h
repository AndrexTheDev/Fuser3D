// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The application: everything the shell has built, in one object that a loop can run.
//
// Until now every layer existed on its own - theme, tokens, layout, five draw passes, the display
// list, damage, batches, a rasteriser - and none of them had ever been assembled into a frame that a
// person could look at. That is what this file is: not a window (there is no platform window here),
// but the thing a window would call. `open` reads the theme and lays the editors out, `render` builds
// one frame of pixels, `resize` lays it out again, and `write_ppm` puts the result where a human can
// see it.
//
// Three decisions worth naming:
//
//  * **A frame is a value, not a side effect.** `render()` returns the frame's numbers - items,
//    batches, quads painted, pixels touched, the hash of the image - and the surface is reachable as
//    `surface()`. So "the application runs" is asserted in a test without a window, a GPU or a clock,
//    and the same call is what a real backend would drive.
//
//  * **Deterministic.** No wall clock, no randomness, no frame history: frame N is a pure function of
//    (theme, size, scale, state). A screenshot that changes between two runs is not a screenshot.
//
//  * **It refuses before it draws.** A theme that does not read, a surface too small to hold the
//    editors' minimum, a scale outside the range the shell supports - each is a sentence from `open`,
//    not a frame with an odd colour. An application that starts with a broken theme and shows grey
//    has told the user nothing about what went wrong.

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "../shell/editors/outliner_draw.h"
#include "../shell/editors/properties_draw.h"
#include "../shell/editors/reflow_draw.h"
#include "../shell/paint.h"
#include "../shell/renderer.h"
#include "../shell/surface.h"
#include "sculper/btheme_reader.h"

namespace sculper::app {

/// The one frame number the application reports back. Every field is measured during `render`.
struct FrameReport {
  std::uint32_t frame = 0;         ///< the frame's index, from 0
  std::uint32_t items = 0;         ///< items in the display list
  std::uint32_t items_dropped = 0; ///< items the list refused (full)
  std::uint32_t batches = 0;       ///< batches the plan asked for
  std::uint32_t quads = 0;         ///< quads painted
  std::uint32_t quads_refused = 0; ///< quads outside their scissor or the surface
  std::uint64_t pixels = 0;        ///< pixel writes
  std::uint32_t damage_permille = 0;
  std::uint64_t hash = 0;          ///< FNV-1a over the finished surface
  std::uint32_t areas = 0;         ///< editors laid out
};

struct ApplicationSettings {
  std::int32_t width = 1600;
  std::int32_t height = 900;
  float scale = 1.0f;              ///< user scale, 1.0 .. 2.5 (the shell's range)
  std::string theme_path;          ///< the btheme image; empty means "no theme, use the defaults"
  bool overlay = false;            ///< draw the frame-time overlay corner
};

/// The application. Not copyable: it owns a surface, a display list and the theme bytes.
class Application {
 public:
  Application() = default;
  Application(const Application&) = delete;
  Application& operator=(const Application&) = delete;

  /// Reads the theme, lays the editors out and allocates the frame storage. On failure `reason` says
  /// what is wrong, in a sentence, and the object is left closed.
  bool open(const ApplicationSettings& settings, std::string* reason);
  void close();
  bool is_open() const { return surface_.valid(); }

  const ApplicationSettings& settings() const { return settings_; }
  const sculper::shell::Surface& surface() const { return surface_; }
  const sculper::shell::editors::Layout& layout() const { return layout_; }
  const std::string& theme_name() const { return theme_name_; }
  /// What the last frame put on the surface, in paint order. The headless stream reads it to answer
  /// "what is drawn where", which is otherwise only observable by looking at pixels.
  const sculper::shell::DisplayList& display_list() const { return list_; }

  /// Lays the editors out again for a new size. Returns false (and keeps the old layout) when the
  /// size cannot hold them; `reason` says why.
  bool resize(std::int32_t width, std::int32_t height, std::string* reason);

  /// Renders the next frame into `surface()`. Returns what happened; every field is measured.
  FrameReport render();

  /// Writes the last rendered frame as a binary PPM. `error` gets the reason on failure.
  bool write_ppm(const std::string& path, std::string* error) const;

  /// The same frame as a PNG: the format a user double-clicks. Same pixels, same hash - the encoder
  /// lives in `Surface` so that a test can check both files against one surface.
  bool write_png(const std::string& path, std::string* error) const;

 private:
  void compose_display_list();
  void load_palette();
  void draw_editor_content();

  ApplicationSettings settings_{};
  sculper::shell::Surface surface_{};
  sculper::shell::DisplayList list_{nullptr, nullptr, 0};
  sculper::shell::Damage damage_{};
  sculper::shell::Rgba background_{};
  sculper::shell::Plan plan_{};
  sculper::shell::editors::Layout layout_{};
  sculper::shell::editors::Palette palette_{};
  /// One palette per editor kind: a theme names three different backgrounds, and a window whose
  /// panels all share one colour reads as a single dark rectangle.
  std::array<sculper::shell::editors::Palette, 3> area_palettes_{};
  sculper::shell::Rgba chrome_{};  ///< separators and hairlines
  /// The two content passes' palettes, mapped from the theme the same way as the chrome.
  sculper::shell::editors::OutlinerPalette outliner_palette_{};
  sculper::shell::editors::PropertiesPalette properties_palette_{};
  /// Scratch for the properties layout: the pass hands back one item per row drawn, into caller
  /// storage, because nothing on the frame path allocates.
  std::vector<sculper::shell::editors::PropertyItem> property_items_{};
  sculper::shell::Rgba header_{};  ///< the top and status bars
  std::vector<std::uint8_t> theme_bytes_{};
  std::vector<sculper::shell::Item> items_{};      ///< display-list storage, sized once
  std::vector<sculper::shell::ItemId> ids_{};
  std::vector<sculper::shell::Quad> quads_{};      ///< plan storage, sized once
  std::vector<sculper::shell::Batch> batch_storage_{};
  std::string theme_name_{};
  std::uint32_t frame_index_ = 0;
  FrameReport last_{};
};

}  // namespace sculper::app
