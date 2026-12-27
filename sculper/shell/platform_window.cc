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

#include <array>
#include <cstring>

namespace sculper::shell {
namespace {

constexpr const wchar_t* kClassName = L"SculperWindowClass";
constexpr const wchar_t* kTitleFallback = L"Sculper";

/// Whether a message is input for the application at all. The list is explicit because
/// `DefWindowProcW` must still see everything else - a window procedure that swallowed a message it
/// did not understand is a window that stops behaving like a window.
bool is_input_message(UINT message) {
  switch (message) {
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
    case WM_CHAR:
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
      return true;
    default:
      break;
  }
  return false;
}

/// The modifier bits as `GetKeyState` reports them *now*. The message's own `wparam` does not carry
/// them for every message, and the state at the moment of dispatch is the state the user had when
/// they pressed the key.
std::uint32_t current_modifiers() {
  std::uint32_t mods = 0;
  if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) mods |= input::win32::kModShift;
  if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) mods |= input::win32::kModCtrl;
  if ((GetKeyState(VK_MENU) & 0x8000) != 0) mods |= input::win32::kModAlt;
  if (((GetKeyState(VK_LWIN) & 0x8000) != 0) || ((GetKeyState(VK_RWIN) & 0x8000) != 0)) {
    mods |= input::win32::kModWin;
  }
  return mods;
}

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
  bool focused = true;  ///< a window that was just shown has the focus

  /// The input ring. Fixed, because a window procedure may not allocate and may not block: the
  /// platform calls it from inside its own dispatch.
  static constexpr std::uint32_t kInputCapacity = 64;
  std::array<input::Win32Message, kInputCapacity> inputs{};
  std::uint32_t input_head = 0;
  std::uint32_t input_count = 0;
  std::uint32_t input_dropped = 0;

  void push_input(const input::Win32Message& message) {
    if (input_count == kInputCapacity) {
      ++input_dropped;
      return;
    }
    inputs[(input_head + input_count) % kInputCapacity] = message;
    ++input_count;
  }

  ~Impl() { release_bitmap(); }

  /// The window procedure as a static member: a free function cannot name a private nested type, and
  /// making `Impl` public to satisfy the calling convention would leak the backend into the header.
  static LRESULT CALLBACK proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

  /// `MSG` to the fields the translation reads. `lparam`'s bit fields are documented as 16 bits of x,
  /// 16 of y (or of a scan code and its flags for a key), and unpacking them with the wrong sign is
  /// the classic way to lose the left half of a multi-monitor desktop.
  void read_message(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    input::Win32Message unpacked;
    unpacked.id = message;
    unpacked.virtual_key = static_cast<std::uint16_t>(wparam);
    // `lparam_bits`, not `bits`: `Impl::bits` is the device bitmap's memory, and a local that hides it
    // is C4458 under MSVC's `/W4` — found by CI, because this half of the file is not compiled on the
    // platforms that build the rest of the suite.
    const std::uintptr_t lparam_bits = static_cast<std::uintptr_t>(lparam);
    unpacked.scan = static_cast<std::uint16_t>((lparam_bits >> 16) & 0xFFu);
    unpacked.extended = (lparam_bits & (std::uintptr_t{1} << 24)) != 0;
    unpacked.repeat = (lparam_bits & (std::uintptr_t{1} << 30)) != 0;
    unpacked.character = message == WM_CHAR ? static_cast<std::uint16_t>(wparam) : 0;
    unpacked.button = (message == WM_XBUTTONDOWN || message == WM_XBUTTONUP)
                          ? static_cast<std::uint16_t>(HIWORD(wparam))
                          : 0;
    std::int32_t x = static_cast<std::int32_t>(static_cast<std::int16_t>(lparam_bits & 0xFFFFu));
    std::int32_t y =
        static_cast<std::int32_t>(static_cast<std::int16_t>((lparam_bits >> 16) & 0xFFFFu));
    const bool wheel = message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL;
    if (wheel) {
      // A wheel message carries *screen* coordinates, every other mouse message client ones. Taking
      // them as client pixels puts the wheel event in the wrong place on any window that is not at
      // the top-left corner of the desktop.
      POINT point{x, y};
      if (ScreenToClient(window, &point) != 0) {
        x = point.x;
        y = point.y;
      }
      unpacked.wheel_delta = static_cast<std::int16_t>(HIWORD(wparam));
    }
    unpacked.x = x;
    unpacked.y = y;
    unpacked.mods = current_modifiers();
    // AltGr is LCtrl+RAlt on this platform; the translation drops the synthesised Ctrl while it is
    // held, so typing `@` on a German layout does not fire Ctrl+Alt+E.
    unpacked.altgr = ((GetKeyState(VK_RMENU) & 0x8000) != 0) &&
                     ((GetKeyState(VK_LCONTROL) & 0x8000) != 0);
    unpacked.time_ms = static_cast<std::uint32_t>(GetMessageTime());
    push_input(unpacked);
  }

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
    case WM_SETFOCUS:
      if (self != nullptr) self->focused = true;
      return 0;
    case WM_KILLFOCUS:
      if (self != nullptr) self->focused = false;
      return 0;
    case WM_CLOSE:
      // Closing is the caller's business: the flag makes `pump` return false, and the program leaves
      // its loop and tears the window down in order.
      if (self != nullptr) self->closing = true;
      return 0;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
    default:
      // Collected, not acted on: the loop takes these out and hands them to the translation. The
      // platform's own default processing still runs below, because a window that stops behaving
      // like a window is a window the user cannot move.
      if (self != nullptr && is_input_message(message)) self->read_message(hwnd, message, wparam, lparam);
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

bool PlatformWindow::take_input(input::Win32Message* message) {
  if (impl_ == nullptr || impl_->input_count == 0) return false;
  if (message != nullptr) *message = impl_->inputs[impl_->input_head];
  impl_->input_head = (impl_->input_head + 1) % Impl::kInputCapacity;
  --impl_->input_count;
  return true;
}

std::uint32_t PlatformWindow::input_dropped() const {
  return impl_ != nullptr ? impl_->input_dropped : 0u;
}

bool PlatformWindow::has_focus() const { return impl_ != nullptr && impl_->focused; }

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

bool PlatformWindow::take_input(input::Win32Message*) { return false; }
std::uint32_t PlatformWindow::input_dropped() const { return 0; }
bool PlatformWindow::has_focus() const { return false; }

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
