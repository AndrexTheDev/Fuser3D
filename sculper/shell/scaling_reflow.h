// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What happens to a window when the monitor under it changes its scale.
//
// `scaling.h` answers "where is this pixel at this scale". This file answers the harder question:
// a window is dragged from a 100 % monitor onto a 200 % one, and *something* has to decide the new
// size, the new position and whether the UI has to be laid out again. Windows sends
// `WM_DPICHANGED` with a suggested rectangle; taking that rectangle unexamined is how a window
// either shrinks its content to half or grows into the next screen.
//
// Four rules, each of them a bug report if it is missing:
//
//   * **The logical size is what survives.** A window that is 800x600 logical units stays 800x600
//     logical units: at 200 % it becomes 1600x1200 device pixels. Preserving the *device* size
//     would halve everything inside it, and preserving the pixel size of every child is how a
//     layout ends up with text that no longer fits its buttons.
//
//   * **The plan says whether anything has to happen.** `needed == false` means: do not call
//     `SetWindowPos`, do not re-layout. A reflow that always fires is a reflow that loops - the
//     window move we cause produces the next event, which produces the next move.
//
//   * **Hysteresis at the boundary.** With "largest intersection wins" alone, a window dragged
//     across the seam flips its layout at 51 against 49 percent - possibly several times per second,
//     every flip a full re-layout and a re-rasterisation of every glyph. The policy keeps the
//     current scale until the other monitor covers a clear majority (default 60 %) of the window.
//
//   * **Stay reachable.** A window whose logical size does not fit the new monitor is shrunk to it
//     and marked `clamped`; a window that would end up completely off every monitor is moved onto
//     the target monitor. A reflow that scrolls the title bar off-screen is indistinguishable from
//     a crash.

#pragma once

#include <cstdint>

#include "scaling.h"

namespace sculper::shell {

/// What to do about the current window, in device pixels.
struct Reflow {
  /// False when the window is already right: no move, no re-layout, no event.
  bool needed = false;
  float from_scale = 0.0f;  ///< 0.0 when no monitor covered the window before
  float to_scale = 1.0f;
  Rect window;              ///< the rectangle to apply
  bool resized = false;     ///< the device size changes (always true when the scale changes)
  bool moved = false;       ///< the anchor had to move to stay on a monitor
  bool clamped = false;     ///< the logical size did not fit; the window was shrunk to the monitor
};

/// Decides the reflow. Stateless: the current scale comes in, the decision comes out, which is what
/// makes a whole drag across two monitors a loop in a test instead of a manual experiment.
class ReflowPolicy {
 public:
  /// `hysteresis` is the share of the window (0.5 - 1.0) the new monitor must cover before the
  /// scale follows the pointer. 0.5 means "largest intersection wins", which is the Windows rule
  /// and the reason this class exists; below 0.5 is clamped, above 1.0 makes a switch impossible.
  explicit ReflowPolicy(float hysteresis = 0.60f);

  float hysteresis() const { return hysteresis_; }

  /// `current_scale` is the scale the window is laid out at right now (0.0 when unknown, which
  /// disables the hysteresis and falls back to the largest intersection).
  Reflow plan(const Rect& current_window, const MonitorScales& monitors, float current_scale,
              float user_scale_factor = 1.0f) const;

 private:
  float hysteresis_;
};

}  // namespace sculper::shell
