// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The POSIX sandbox: four rlimits, set in the child between fork and exec.
//
// rlimits are the smallest true statement that can be made about a plugin's cost: the kernel enforces
// them, they cannot be raised again by the plugin, and they hold even if the plugin never reads a
// line of the protocol. They are not a jail - see the header for what is missing on purpose.

#include "sandbox.h"

#include <algorithm>

#if !defined(_WIN32)
#include <cerrno>
#include <cstring>
#include <sys/resource.h>
#endif

namespace sculper::plugins {
namespace {

constexpr std::uint64_t kMinAddressSpace = 8ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaxAddressSpace = 64ull * 1024ull * 1024ull * 1024ull;
constexpr std::uint64_t kMinFileBytes = 64ull * 1024ull;
constexpr std::uint64_t kMaxFileBytes = 8ull * 1024ull * 1024ull * 1024ull;
constexpr std::uint32_t kMinCpuSeconds = 1;
constexpr std::uint32_t kMaxCpuSeconds = 3600;
constexpr std::uint32_t kMinOpenFiles = 8;
constexpr std::uint32_t kMaxOpenFiles = 65536;

std::uint64_t clamp_u64(std::uint64_t value, std::uint64_t low, std::uint64_t high) {
  return std::min(std::max(value, low), high);
}

}  // namespace

SandboxLimits SandboxLimits::sane() const {
  SandboxLimits limits = *this;
  if (limits.address_space_bytes != 0) {
    limits.address_space_bytes =
        clamp_u64(limits.address_space_bytes, kMinAddressSpace, kMaxAddressSpace);
  }
  if (limits.file_bytes != 0) {
    limits.file_bytes = clamp_u64(limits.file_bytes, kMinFileBytes, kMaxFileBytes);
  }
  if (limits.cpu_seconds != 0) {
    limits.cpu_seconds = std::min(std::max(limits.cpu_seconds, kMinCpuSeconds), kMaxCpuSeconds);
  }
  if (limits.open_files != 0) {
    limits.open_files = std::min(std::max(limits.open_files, kMinOpenFiles), kMaxOpenFiles);
  }
  return limits;
}

bool SandboxLimits::limits_anything() const {
  return address_space_bytes != 0 || cpu_seconds != 0 || file_bytes != 0 || open_files != 0;
}

SandboxLimits default_plugin_limits() {
  SandboxLimits limits;
  limits.address_space_bytes = 0;  // the sanitizers and a real renderer need terabytes of virtual space
  limits.cpu_seconds = 0;          // baking a mesh for a minute is not a crash
  limits.file_bytes = 64ull * 1024ull * 1024ull;
  limits.open_files = 256;
  return limits;
}

const char* sandbox_limit_name(int index) {
  switch (index) {
    case 0:
      return "RLIMIT_AS";
    case 1:
      return "RLIMIT_CPU";
    case 2:
      return "RLIMIT_FSIZE";
    case 3:
      return "RLIMIT_NOFILE";
    default:
      return "unknown";
  }
}

#if defined(_WIN32)

bool sandbox_supported() { return true; }

// Nothing to do here on Windows: the limits are a job object, and a job has to exist *before* the
// process does, so the transport applies it (`named_pipe.cc`) instead of the child applying it to
// itself. Kept as a refusing function rather than a silent no-op, so a caller that reaches it learns
// that it used the wrong mechanism.
bool apply_sandbox(const SandboxLimits& limits, std::string* error) {
  (void)limits;
  if (error != nullptr) {
    *error = "rlimits are set inside the child on POSIX; on Windows the transport applies a job object";
  }
  return false;
}

bool sandbox_can_express(const SandboxLimits& limits) {
  const SandboxLimits sane = limits.sane();
  return sane.file_bytes == 0 && sane.open_files == 0;
}

#else

bool sandbox_can_express(const SandboxLimits& limits) {
  (void)limits;  // all four are rlimits: this platform can express every number the caller asks for
  return true;
}

bool sandbox_supported() { return true; }

bool apply_sandbox(const SandboxLimits& limits, std::string* error) {
  if (error != nullptr) error->clear();
  const SandboxLimits wanted = limits.sane();

  struct Entry {
    int resource;
    std::uint64_t value;
    const char* name;
  };
  // Soft and hard are the same on purpose: a plugin that could raise its own limit is not limited.
  const Entry entries[] = {
      {RLIMIT_AS, wanted.address_space_bytes, "RLIMIT_AS"},
      {RLIMIT_CPU, wanted.cpu_seconds, "RLIMIT_CPU"},
      {RLIMIT_FSIZE, wanted.file_bytes, "RLIMIT_FSIZE"},
      {RLIMIT_NOFILE, wanted.open_files, "RLIMIT_NOFILE"},
  };
  for (const Entry& entry : entries) {
    if (entry.value == 0) continue;  // zero means "no limit", and the process already has none
    struct rlimit value;
    value.rlim_cur = static_cast<rlim_t>(entry.value);
    value.rlim_max = static_cast<rlim_t>(entry.value);
    if (::setrlimit(entry.resource, &value) != 0) {
      if (error != nullptr) {
        *error = std::string(entry.name) + ": " + std::strerror(errno);
      }
      return false;
    }
  }
  return true;
}

#endif  // defined(_WIN32)

}  // namespace sculper::plugins
