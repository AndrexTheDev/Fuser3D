// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Win32 window, and the honest refusal everywhere else. See the header for why the loop lives in
// the program and not here.

#include "platform_window.h"

#if defined(_WIN32)

// A window is a window: `min` and `max` are macros in windows.h, and this build compiles with
// shadowing and conversion warnings as errors.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstring>

namespace sculper::shell {
namespace {

constexpr const wchar_t* kClassName = L"SculperWindowClass";
constexpr const wchar_t* kTitleFallback = L"Sculper";

}  // namespace

struct PlatformWindow::Impl {
  HWND hwnd = nullptr;
  HDC memory = nullptr;
  HBITMAP bitmap = nullptr;
  void* bits = nullptr;
  // Two pairs, and they are not the same number: the window's client size comes from WM_SIZE, the
  // bitmap's size comes from the surface that was handed to `present`. Sharing one pair is how a
  // resize makes the cache believe a stale, smaller device bitmap is still the right one - and the
  // copy then writes past its end. CI found that as a SEGFAULT on the first run that resized.
  std::int32_t window_width = 0;
  std::int32_t window_height = 0;
  std::int32_t bitmap_width = 0;
  std::int32_t bitmap_height = 0;
  bool resized = false;
  bool closing = false;

  ~Impl() { release_bitmap(); }

  /// The window procedure as a static member: a free function cannot name a private nested type, and
  /// making `Impl` public to satisfy the calling convention would leak the backend into the header.
  static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

  void release_bitmap() {
    bitmap_width = 0;
    bitmap_height = 0;
    if (bitmap != nullptr) {
      DeleteObject(bitmap);
      bitmap = nullptr;
      bits = nullptr;
    }
    if (memory != nullptr) {
      DeleteDC(memory);
      memory = nullptr;
    }
  }

  bool ensure_bitmap(const Surface& surface) {
    if (bitmap != nullptr && bitmap_width == surface.width() && bitmap_height == surface.height()) {
      return true;
    }
    release_bitmap();
    BITMAPINFO info{};
    info.bmiHeader.biSize = static_cast<DWORD>(sizeof(BITMAPINFOHEADER));
    info.bmiHeader.biWidth = surface.width();
    // Negative: top-down, so row 0 of the surface is row 0 of the bitmap. A bottom-up DIB would show
    // the interface mirrored, which is a mistake everybody makes exactly once.
    info.bmiHeader.biHeight = -surface.height();
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(hwnd);
    if (screen == nullptr) return false;
    memory = CreateCompatibleDC(screen);
    ReleaseDC(hwnd, screen);
    if (memory == nullptr) return false;
    bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bitmap == nullptr || bits == nullptr) {
      release_bitmap();
      return false;
    }
    SelectObject(memory, bitmap);
    bitmap_width = surface.width();
    bitmap_height = surface.height();
    return true;
  }
};

LRESULT CALLBACK PlatformWindow::Impl::proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
  (void)wparam;  // nothing here reads a keyboard yet; the parameter is part of the signature
  auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
  switch (message) {
    case WM_NCCREATE: {
      const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
      return TRUE;
    }
    case WM_SIZE: {
      if (self != nullptr) {
        self->window_width = static_cast<std::int32_t>(LOWORD(lparam));
        self->window_height = static_cast<std::int32_t>(HIWORD(lparam));
        self->resized = true;
      }
      return 0;
    }
    case WM_CLOSE:
      // Closing is the caller's business: the flag makes `pump` return false, and the program leaves
      // its loop and tears the window down in order.
      if (self != nullptr) self->closing = true;
      return 0;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd, message, wparam, lparam);
}

PlatformWindow::PlatformWindow() : impl_(std::make_unique<Impl>()) {}
PlatformWindow::~PlatformWindow() { close(); }

bool PlatformWindow::supported() { return true; }
const char* PlatformWindow::unsupported_reason() { return ""; }

bool PlatformWindow::open(std::int32_t width, std::int32_t height, const std::string& title,
                          std::string* reason) {
  if (is_open()) {
    if (reason != nullptr) *reason = "a window is already open";
    return false;
  }
  if (width <= 0 || height <= 0) {
    if (reason != nullptr) {
      *reason = "a window of " + std::to_string(width) + "x" + std::to_string(height) +
                " has no client area to draw in";
    }
    return false;
  }
  HINSTANCE instance = GetModuleHandleW(nullptr);
  WNDCLASSEXW klass{};
  klass.cbSize = static_cast<UINT>(sizeof(WNDCLASSEXW));
  klass.lpfnWndProc = &PlatformWindow::Impl::proc;
  klass.hInstance = instance;
  // MAKEINTRESOURCEW, not IDC_ARROW: the IDC_ macros expand to the *ANSI* resource pointer when
  // the project does not define UNICODE, and MSVC then refuses the call with C2664. Found by CI,
  // on the first run of this file, exactly where it should be found.
  klass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW
  klass.lpszClassName = kClassName;
  // Registering twice is harmless and registering once per process is enough; the return value is
  // deliberately not checked, because "already registered" is the ordinary case on the second open.
  RegisterClassExW(&klass);

  std::wstring wide_title;
  if (title.empty()) {
    wide_title = kTitleFallback;
  } else {
    const int needed = MultiByteToWideChar(CP_UTF8, 0, title.c_str(), -1, nullptr, 0);
    if (needed > 0) {
      wide_title.resize(static_cast<std::size_t>(needed));
      MultiByteToWideChar(CP_UTF8, 0, title.c_str(), -1, wide_title.data(), needed);
      wide_title.resize(static_cast<std::size_t>(needed - 1));
    }
  }
  if (wide_title.empty()) wide_title = kTitleFallback;

  // The size asked for is the *client* area: AdjustWindowRectEx adds the border and the title bar.
  RECT rect{0, 0, width, height};
  const DWORD style = WS_OVERLAPPEDWINDOW;
  AdjustWindowRectEx(&rect, style, FALSE, 0);
  HWND hwnd = CreateWindowExW(0, kClassName, wide_title.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT,
                              static_cast<int>(rect.right - rect.left),
                              static_cast<int>(rect.bottom - rect.top), nullptr, nullptr,
                              instance, impl_.get());
  if (hwnd == nullptr) {
    if (reason != nullptr) {
      *reason = "the platform refused to create a window (error " + std::to_string(GetLastError()) +
                ")";
    }
    return false;
  }
  impl_->hwnd = hwnd;
  impl_->window_width = width;
  impl_->window_height = height;
  impl_->resized = false;
  impl_->closing = false;
  ShowWindow(hwnd, SW_SHOWNORMAL);
  UpdateWindow(hwnd);
  return true;
}

void PlatformWindow::close() {
  if (impl_ == nullptr) return;
  if (impl_->hwnd != nullptr) {
    DestroyWindow(impl_->hwnd);
    impl_->hwnd = nullptr;
  }
  impl_->release_bitmap();
  impl_->closing = false;
  impl_->resized = false;
}

bool PlatformWindow::is_open() const { return impl_ != nullptr && impl_->hwnd != nullptr; }

bool PlatformWindow::pump() {
  if (!is_open()) return false;
  MSG message{};
  while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) != 0) {
    if (message.message == WM_QUIT) {
      impl_->closing = true;
      break;
    }
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  return !impl_->closing && is_open();
}

bool PlatformWindow::take_resize(std::int32_t* width, std::int32_t* height) {
  if (impl_ == nullptr || !impl_->resized) return false;
  impl_->resized = false;
  if (width != nullptr) *width = impl_->window_width;
  if (height != nullptr) *height = impl_->window_height;
  return impl_->window_width > 0 && impl_->window_height > 0;
}

void PlatformWindow::request_client_size(std::int32_t width, std::int32_t height) {
  if (!is_open() || width <= 0 || height <= 0) return;
  RECT rect{0, 0, width, height};
  AdjustWindowRectEx(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0);
  SetWindowPos(impl_->hwnd, nullptr, 0, 0, static_cast<int>(rect.right - rect.left),
               static_cast<int>(rect.bottom - rect.top),
               static_cast<UINT>(SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
}

bool PlatformWindow::present(const Surface& surface, std::string* failure) {
  if (!is_open() || !surface.valid()) {
    if (failure != nullptr) *failure = "no open window or no pixels to show";
    return false;
  }
  if (!impl_->ensure_bitmap(surface)) {
    if (failure != nullptr) *failure = "the platform refused to allocate a device bitmap";
    return false;
  }
  // Premultiplied RGBA to the platform's BGRA. The frame is opaque, so the premultiplied channel is
  // the colour; a semi-transparent pixel would composite over black here, which is what a window
  // without per-pixel transparency shows anyway.
  auto* target = static_cast<std::uint8_t*>(impl_->bits);
  const std::uint8_t* source = surface.data();
  const std::size_t pixels = static_cast<std::size_t>(surface.width()) *
                             static_cast<std::size_t>(surface.height());
  for (std::size_t i = 0; i < pixels; ++i) {
    const std::uint8_t* from = source + i * 4;
    std::uint8_t* to = target + i * 4;
    to[0] = from[2];
    to[1] = from[1];
    to[2] = from[0];
    to[3] = from[3];
  }
  HDC window_dc = GetDC(impl_->hwnd);
  if (window_dc == nullptr) {
    if (failure != nullptr) *failure = "the window has no device context";
    return false;
  }
  const BOOL painted = BitBlt(window_dc, 0, 0, surface.width(), surface.height(), impl_->memory, 0, 0,
                              SRCCOPY);
  ReleaseDC(impl_->hwnd, window_dc);
  if (painted == 0) {
    if (failure != nullptr) *failure = "the platform refused to blit the frame";
    return false;
  }
  return true;
}

}  // namespace sculper::shell

#else  // no window system in this build

namespace sculper::shell {
struct PlatformWindow::Impl {};

PlatformWindow::PlatformWindow() = default;
PlatformWindow::~PlatformWindow() = default;

bool PlatformWindow::supported() { return false; }

const char* PlatformWindow::unsupported_reason() {
  return "this build has no window system on this platform yet - Win32 is the one that exists, and "
         "the frames it would show are the ones the program already renders into a file";
}

bool PlatformWindow::open(std::int32_t, std::int32_t, const std::string&, std::string* reason) {
  if (reason != nullptr) *reason = unsupported_reason();
  return false;
}

void PlatformWindow::close() {}
bool PlatformWindow::is_open() const { return false; }
bool PlatformWindow::pump() { return false; }

bool PlatformWindow::take_resize(std::int32_t* width, std::int32_t* height) {
  if (width != nullptr) *width = 0;
  if (height != nullptr) *height = 0;
  return false;
}

void PlatformWindow::request_client_size(std::int32_t, std::int32_t) {}

bool PlatformWindow::present(const Surface&, std::string* failure) {
  if (failure != nullptr) *failure = unsupported_reason();
  return false;
}

}  // namespace sculper::shell

#endif
