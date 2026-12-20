// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The window: it opens, it takes a frame, it reports a resize, it closes - or it says why it cannot.
//
// What is checked, and what is deliberately not:
//
//  * **The refusal is a sentence, not a crash.** On a platform without a backend every call is safe
//    and `open` explains itself. That is the contract the program relies on to print one line and
//    exit 2 instead of dying in a null handle.
//
//  * **On Windows the whole cycle runs for real**: open a window of a known client size, take the
//    size the platform reports, blit a frame into it, ask for a different client size, pump until the
//    resize arrives, blit again, close. No mouse and no human - which is the only reason this can be
//    a test at all.
//
//  * **Not checked: what the pixels look like on screen.** A test that photographed a window would
//    test the compositor. The frame itself is checked where it is made (`test_application`), and the
//    blit is checked by its return value; the two together are as far as a unit test honestly goes.
//
// The number of checks differs between platforms on purpose: on Windows there is a window, elsewhere
// there is a sentence. A test that padded itself to the same count would be testing the counter.
//
// Run: make -C sculper/tests test

#include "../shell/platform_window.h"
#include "../shell/surface.h"

#include <cstdint>
#include <cstdio>
#include <string>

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

using sculper::shell::PlatformWindow;
using sculper::shell::Rgba;
using sculper::shell::Surface;

/// Without a backend, every call has to be harmless and `open` has to explain itself. This runs on
/// Linux, macOS and wherever else the build lands - which is where a stub that lied would show up.
void test_without_a_backend_there_is_a_sentence() {
  if (PlatformWindow::supported()) {
    CHECK(std::string(PlatformWindow::unsupported_reason()).empty());
    return;
  }
  CHECK(std::string(PlatformWindow::unsupported_reason()).find("window") != std::string::npos);

  PlatformWindow window;
  std::string reason;
  CHECK(!window.open(800, 600, "Sculper", &reason));
  CHECK(!reason.empty());
  CHECK(!window.is_open());
  CHECK(!window.pump());

  std::int32_t width = -1;
  std::int32_t height = -1;
  CHECK(!window.take_resize(&width, &height));
  CHECK(width == 0);
  CHECK(height == 0);

  Surface surface(4, 4);
  surface.clear(Rgba{1, 2, 3, 255});
  std::string failure;
  CHECK(!window.present(surface, &failure));
  CHECK(!failure.empty());

  window.request_client_size(1024, 640);  // declined silently, not a crash
  window.close();                        // and closing twice is fine
  window.close();
  CHECK(!window.is_open());
}

/// The real thing, where there is a real thing to do.
void test_a_window_opens_presents_resizes_and_closes() {
  if (!PlatformWindow::supported()) return;

  PlatformWindow window;
  std::string reason = "not empty";
  CHECK(!window.open(0, 0, "Sculper", &reason));  // no client area
  CHECK(!reason.empty());

  reason.clear();
  const bool opened = window.open(800, 600, "Sculper", &reason);
  if (!opened) std::printf("  open failed: %s\n", reason.c_str());
  CHECK(opened);
  CHECK(reason.empty());
  CHECK(window.is_open());

  // A second open on an open window is a refusal, not a second window.
  std::string again;
  CHECK(!window.open(640, 480, "again", &again));
  CHECK(!again.empty());

  // Whether the client size is reported during creation or on the first pump is the platform's
  // business - both are legitimate, and asserting one order is how a test becomes flaky on somebody
  // else's machine. What matters is that it arrives, and that it is the *client* size.
  std::int32_t width = 0;
  std::int32_t height = 0;
  bool got_size = false;
  for (int attempt = 0; attempt < 10 && !got_size; ++attempt) {
    window.pump();
    got_size = window.take_resize(&width, &height);
  }
  std::printf("  reported client size: %dx%d\n", static_cast<int>(width),
              static_cast<int>(height));
  CHECK(got_size);
  CHECK(width == 800);
  CHECK(height == 600);

  CHECK(window.pump());

  Surface surface(800, 600);
  surface.clear(Rgba{10, 20, 30, 255});
  surface.fill(sculper::shell::Rect{0, 0, 800, 28}, Rgba{40, 50, 60, 255}, surface.bounds());
  std::string failure;
  const bool presented = window.present(surface, &failure);
  if (!presented) std::printf("  present failed: %s\n", failure.c_str());
  CHECK(presented);
  CHECK(failure.empty());

  // A resize from the platform arrives through the message queue, so it needs the loop to turn - but
  // not forever: twenty pumps are more than a window message takes, and a hang here would freeze CI.
  window.request_client_size(1024, 640);
  bool resized = false;
  for (int attempt = 0; attempt < 60 && !resized; ++attempt) {
    window.pump();
    resized = window.take_resize(&width, &height);
  }
  std::printf("  after request_client_size(1024, 640): %dx%d\n", static_cast<int>(width),
              static_cast<int>(height));
  CHECK(resized);
  CHECK(width == 1024);
  CHECK(height == 640);

  Surface bigger(1024, 640);
  bigger.clear(Rgba{5, 6, 7, 255});
  CHECK(window.present(bigger, &failure));

  window.close();
  CHECK(!window.is_open());
  window.close();  // idempotent
  CHECK(!window.pump());
}

}  // namespace

int main() {
  test_without_a_backend_there_is_a_sentence();
  test_a_window_opens_presents_resizes_and_closes();

  std::printf("platform window\n  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
