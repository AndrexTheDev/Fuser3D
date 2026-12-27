// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The window. Everything below this file is finished and everything above it was a claim: the theme,
// the layout, the five draw passes, the display list, the damage region, the batching and the
// reference rasteriser all work - and the result went into a file, because there was nothing that
// could put pixels on a screen.
//
// This is the smallest thing that closes that gap, and it is deliberately small:
//
//  * **The window owns no state the application needs.** It reports a size when the platform changed
//    it, and it takes a finished surface. It does not know what a frame *is*, which is why the loop
//    lives in the program and why a test can drive it without a mouse.
//
//  * **One backend, honestly.** Win32 is implemented, because the first person who wanted to look at
//    a frame runs Windows. On every other platform `supported()` is false and `open` refuses with a
//    sentence - a stub that pretended to open a window would be worse than no window, because the
//    exit code would say "fine" while the screen stayed black.
//
//  * **It presents a copy, not a pointer.** The surface is premultiplied RGBA; the platform wants
//    (usually) BGRA. The conversion happens here, once, into a device bitmap that is reused while the
//    size does not change - a per-frame allocation on the present path is a per-frame stall.

#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "input/platform_events.h"
#include "surface.h"

namespace sculper::shell {

class PlatformWindow {
 public:
  PlatformWindow();
  ~PlatformWindow();
  PlatformWindow(const PlatformWindow&) = delete;
  PlatformWindow& operator=(const PlatformWindow&) = delete;

  /// True when this build can open a window at all. A build without one still renders frames; it
  /// just cannot show them, and saying so is the whole point of the function.
  static bool supported();

  /// Why not, in a sentence a program can print. Empty when `supported()` is true.
  static const char* unsupported_reason();

  /// Opens a window whose *client area* is `width` x `height` (the frame size, not the outer size -
  /// a window that is 1600x900 including its border shows a smaller picture and a layout that was
  /// checked at 1600x900 would be wrong by the height of a title bar).
  bool open(std::int32_t width, std::int32_t height, const std::string& title, std::string* reason);
  void close();
  bool is_open() const;

  /// Pumps the platform's messages without blocking. Returns false once the window is gone - the
  /// caller's loop condition, so that closing the window ends the program instead of the process.
  bool pump();

  /// Takes the client size the platform reported, if it changed since the last call. The caller
  /// resizes its layout in response; ignoring this leaves a picture at the old size in a bigger
  /// window, which looks like a renderer bug and is a bookkeeping one.
  bool take_resize(std::int32_t* width, std::int32_t* height);

  /// Asks the platform for a client area of this size. A test uses it to produce a resize without a
  /// mouse, and a session restore uses it to bring a window back at the size it was left.
  void request_client_size(std::int32_t width, std::int32_t height);

  /// Copies `surface` into the window. `failure` gets the reason when the platform refuses.
  bool present(const Surface& surface, std::string* failure);

  /// One input message, unpacked, in the order the platform sent it. False when there is none.
  ///
  /// The window does **not** decide what a message means: `input::translate` does that, and the
  /// application decides what the resulting event does. This is the seam that keeps a window
  /// procedure from calling into the application - a window procedure runs inside the platform's
  /// dispatch, where allocating or drawing is how a window freezes - and it is also what makes the
  /// whole path testable: a test pushes the same structs a driver would.
  ///
  /// Bounded: a caller that never takes messages keeps the oldest 64 and the rest are dropped and
  /// counted (`input_dropped`). A window procedure that blocked instead would deadlock the platform.
  bool take_input(input::Win32Message* message);

  /// Messages the platform delivered and nobody took. A number, not a silence.
  std::uint32_t input_dropped() const;

  /// Whether the window has the keyboard focus. A window that lost it will never deliver the release
  /// that ends a drag - the platform sends it to whatever took the focus - so the loop uses this to
  /// void the queue and cancel the gesture instead of waiting for an event that is not coming.
  bool has_focus() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace sculper::shell
