// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A plugin that tries to cost more than it is allowed to. It exists so the sandbox can be tested
// against a process that actually misbehaves, instead of against a mock that says "I would have
// failed".
//
// Usage: plugin_greedy <mode> [arguments]
//   alloc <bytes>              allocate and touch; exit 0 on success, 42 when the kernel says no
//   reserve <bytes>            allocate without touching (the address space is what is refused)
//   file <path> <bytes>        write that many bytes; exit 0 on success, 43 when a write fails
//   cpu                        spin until the kernel kills us (RLIMIT_CPU)
//   fds <count>                open that many descriptors; exit 0 on success, 44 when refused
//   plugin <alloc-bytes> <path> <file-bytes>
//                              speak the protocol, then misbehave on the first call
//   spawn <program>            start a helper process; exit 0 if it started, 46 if refused
//   deny <path>                try to open a file the user may read; 0 when it opened (a failure),
//                              47 when the container refused it (the point)
//   container                  ask the token whether this process is in an AppContainer; 47 when it
//                              is, 0 when it is not - the claim cannot be made by the parent alone
//
// The exit codes are the test's assertion: 42/43/44 mean "the limit did what it promised".
//
// On Windows the modes are the ones the platform can answer: `alloc` (committed memory is what a job
// object limits), `cpu`, and `spawn` - the last one because a job object can refuse to let a plugin
// start a helper at all, and that is a claim worth a test rather than a sentence. The modes that name
// a file size or a descriptor count have no Windows equivalent and say so with exit 45.

#if defined(_WIN32)

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

// 42 and 46 are the codes this platform can produce; 43 and 44 belong to the POSIX modes and are
// named in the comment above so the numbering stays one sequence across both implementations.
constexpr int kExitAllocFailed = 42;
constexpr int kExitNoEquivalent = 45;
constexpr int kExitHelperRefused = 46;
constexpr int kExitConfined = 47;  ///< "the container said no" - what the isolation tests want to see

std::size_t number(const char* text) {
  return text != nullptr ? static_cast<std::size_t>(std::strtoull(text, nullptr, 10)) : 0;
}

/// Kept, not freed: the point is the job's accounting of committed memory, and a block that is
/// released returns to where it started. A leak is the measurement here.
std::vector<unsigned char*>& blocks() {
  static std::vector<unsigned char*> kept;
  return kept;
}

/// One mebibyte at a time, every page touched. Committed memory is what `JOB_OBJECT_LIMIT_PROCESS_MEMORY`
/// limits - reserving a terabyte and never touching it is exactly what a Windows job does not count.
bool allocate_and_touch(std::size_t bytes) {
  constexpr std::size_t kStep = 1024 * 1024;
  std::size_t done = 0;
  while (done < bytes) {
    const std::size_t want = bytes - done < kStep ? bytes - done : kStep;
    auto* block = static_cast<volatile unsigned char*>(std::malloc(want));
    if (block == nullptr) return false;
    for (std::size_t offset = 0; offset < want; offset += 4096) block[offset] = 1;
    block[want - 1] = 1;
    blocks().push_back(const_cast<unsigned char*>(block));
    done += want;
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  const char* mode = argc > 1 ? argv[1] : "";
  if (std::strcmp(mode, "alloc") == 0 || std::strcmp(mode, "reserve") == 0) {
    return allocate_and_touch(number(argc > 2 ? argv[2] : "0")) ? 0 : kExitAllocFailed;
  }
  if (std::strcmp(mode, "cpu") == 0) {
    // Something the optimiser cannot remove, and a loop it cannot end: the job's time budget is what
    // stops this.
    std::uint64_t spins = 0;
    for (;;) {
      spins = spins * 1103515245u + 12345u;
      if (spins == 0xFFFFFFFFFFFFFFFFull) std::printf("unreachable\n");
    }
  }
  if (std::strcmp(mode, "spawn") == 0 && argc > 2) {
    std::string command = std::string("\"") + argv[2] + "\" alloc 0";
    std::vector<char> mutable_command(command.begin(), command.end());
    mutable_command.push_back('\0');
    STARTUPINFOA startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const BOOL started = ::CreateProcessA(nullptr, mutable_command.data(), nullptr, nullptr, FALSE, 0,
                                          nullptr, nullptr, &startup, &process);
    if (started == FALSE) {
      std::printf("helper refused (%lu)\n", static_cast<unsigned long>(::GetLastError()));
      return kExitHelperRefused;
    }
    ::TerminateProcess(process.hProcess, 0);
    ::WaitForSingleObject(process.hProcess, 5000);
    ::CloseHandle(process.hProcess);
    ::CloseHandle(process.hThread);
    return 0;
  }
  if (std::strcmp(mode, "container") == 0) {
    // The parent can attach a container and believe it worked; only the child's token says so.
    DWORD inside = 0;
    DWORD returned = 0;
    HANDLE token = nullptr;
    if (::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &token) == FALSE) {
      std::printf("OpenProcessToken failed (%lu)\n", static_cast<unsigned long>(::GetLastError()));
      return kExitNoEquivalent;
    }
    const BOOL asked = ::GetTokenInformation(token, TokenIsAppContainer, &inside, sizeof(inside), &returned);
    ::CloseHandle(token);
    if (asked == FALSE) {
      std::printf("GetTokenInformation failed (%lu)\n", static_cast<unsigned long>(::GetLastError()));
      return kExitNoEquivalent;
    }
    std::printf("TokenIsAppContainer = %lu\n", static_cast<unsigned long>(inside));
    return inside != 0 ? kExitConfined : 0;
  }
  if (std::strcmp(mode, "deny") == 0 && argc > 2) {
    // Opening, not reading: a file the user may read, opened by a process that may not.
    HANDLE file = ::CreateFileA(argv[2], GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
      const DWORD code = ::GetLastError();
      std::printf("opening that path failed with %lu\n", static_cast<unsigned long>(code));
      return (code == ERROR_ACCESS_DENIED || code == ERROR_FILE_NOT_FOUND) ? kExitConfined
                                                                          : kExitNoEquivalent;
    }
    ::CloseHandle(file);
    return 0;
  }
  std::printf("mode %s has no equivalent on Windows\n", mode);
  return kExitNoEquivalent;
}

#else

#include "../plugins/host.h"

#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

using namespace sculper::plugins;

constexpr int kExitAllocFailed = 42;
constexpr int kExitWriteFailed = 43;
constexpr int kExitDescriptorFailed = 44;

bool read_all(int fd, std::uint8_t* out, std::size_t bytes) {
  std::size_t fill = 0;
  while (fill < bytes) {
    const ssize_t got = ::read(fd, out + fill, bytes - fill);
    if (got == 0) return false;
    if (got < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    fill += static_cast<std::size_t>(got);
  }
  return true;
}

bool write_all(int fd, const std::uint8_t* in, std::size_t bytes) {
  std::size_t done = 0;
  while (done < bytes) {
    const ssize_t written = ::write(fd, in + done, bytes - done);
    if (written <= 0) {
      if (written < 0 && errno == EINTR) continue;
      return false;
    }
    done += static_cast<std::size_t>(written);
  }
  return true;
}

bool send_frame(FrameType type, std::uint32_t id, const std::uint8_t* payload,
                std::uint32_t bytes) {
  std::vector<std::uint8_t> frame(static_cast<std::size_t>(kFrameHeaderBytes) + bytes);
  FrameHeader header;
  header.type = type;
  header.id = id;
  header.payload_bytes = bytes;
  if (encode_frame(header, payload, frame.size(), frame.data()) != frame.size()) return false;
  return write_all(STDOUT_FILENO, frame.data(), frame.size());
}

/// Tries to allocate `bytes` of memory that is actually touched: a reservation alone would not exceed
/// an address-space limit on a machine that overcommits.
bool allocate_and_touch(std::size_t bytes) {
  if (bytes == 0) return true;
  auto* block = static_cast<unsigned char*>(std::malloc(bytes));
  if (block == nullptr) return false;
  for (std::size_t offset = 0; offset < bytes; offset += 4096) block[offset] = 1;
  std::free(block);
  return true;
}

bool write_sized_file(const char* path, std::uint64_t bytes) {
  const int fd = ::open(path, O_CREAT | O_TRUNC | O_WRONLY, 0600);
  if (fd < 0) return false;
  std::vector<std::uint8_t> chunk(64 * 1024, 0x5A);
  std::uint64_t written = 0;
  bool ok = true;
  while (written < bytes) {
    const std::uint64_t left = bytes - written;
    const std::size_t take = static_cast<std::size_t>(left < chunk.size() ? left : chunk.size());
    ssize_t got = ::write(fd, chunk.data(), take);
    if (got <= 0) {
      if (got < 0 && errno == EINTR) continue;
      ok = false;
      break;
    }
    written += static_cast<std::uint64_t>(got);
  }
  ::close(fd);
  return ok;
}

std::uint64_t number(const char* text) {
  if (text == nullptr) return 0;
  return std::strtoull(text, nullptr, 10);
}

int speak_protocol(std::size_t alloc_bytes, const char* path, std::uint64_t file_bytes) {
  PluginManifest manifest;
  manifest.version = ProtocolVersion{1, 1};
  manifest.plugin_id = 0x6E33D001u;
  manifest.capabilities.add(Capability::kGeometry);
  std::uint8_t hello[kManifestBytes];
  if (encode_manifest(manifest, hello, sizeof(hello)) != kManifestBytes) return 2;
  if (!send_frame(FrameType::kHello, 0, hello, kManifestBytes)) return 2;

  std::vector<std::uint8_t> payload;
  for (;;) {
    std::uint8_t header_bytes[kFrameHeaderBytes];
    if (!read_all(STDIN_FILENO, header_bytes, kFrameHeaderBytes)) return 0;
    FrameHeader header;
    if (!decode_header(header_bytes, kFrameHeaderBytes, &header)) return 3;
    if (check_frame(header, 1u << 20) != FrameVerdict::kOk) return 3;
    payload.resize(header.payload_bytes);
    if (header.payload_bytes > 0 && !read_all(STDIN_FILENO, payload.data(), header.payload_bytes)) {
      return 0;
    }
    if (header.type == FrameType::kCall) {
      // The misbehaviour: ask for more memory than the budget allows, then for more file than it
      // allows. Whichever limit bites first ends this process - alone, which is the point.
      if (!allocate_and_touch(alloc_bytes)) return kExitAllocFailed;
      if (path != nullptr && file_bytes > 0 && !write_sized_file(path, file_bytes)) {
        return kExitWriteFailed;
      }
      std::uint8_t reply[1] = {1};
      if (!send_frame(FrameType::kReply, header.id, reply, 1)) return 4;
    }
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return 1;
  const std::string mode = argv[1];

  if (mode == "alloc") {
    return allocate_and_touch(static_cast<std::size_t>(number(argc > 2 ? argv[2] : "0")))
               ? 0
               : kExitAllocFailed;
  }
  if (mode == "reserve") {
    // No sweeping touch: an address-space limit is counted against the reservation itself, so a
    // request that does not fit must fail without a page being written. The single volatile write is
    // there because a malloc/free pair whose pointer is never used may be deleted by the optimiser -
    // and then this program would "succeed" without ever asking the kernel for anything, which is
    // exactly the trap this test fell into on one CI runner.
    const std::size_t bytes = static_cast<std::size_t>(number(argc > 2 ? argv[2] : "0"));
    auto* block = static_cast<volatile unsigned char*>(std::malloc(bytes == 0 ? 1 : bytes));
    if (block == nullptr) return kExitAllocFailed;
    block[0] = 1;
    std::free(const_cast<unsigned char*>(block));
    return 0;
  }
  if (mode == "file") {
    // Without this the kernel kills the process with SIGXFSZ before the failing write returns, and
    // the test would be reading a signal instead of an error code.
    ::signal(SIGXFSZ, SIG_IGN);
    if (argc < 4) return 1;
    return write_sized_file(argv[2], number(argv[3])) ? 0 : kExitWriteFailed;
  }
  if (mode == "cpu") {
    volatile std::uint64_t spin = 0;
    for (;;) spin = spin + 1;  // until RLIMIT_CPU ends it
  }
  if (mode == "fds") {
    const std::uint64_t count = number(argc > 2 ? argv[2] : "0");
    std::vector<int> kept;
    for (std::uint64_t index = 0; index < count; ++index) {
      const int fd = ::open("/dev/null", O_RDONLY);
      if (fd < 0) return kExitDescriptorFailed;
      kept.push_back(fd);
    }
    return 0;
  }
  if (mode == "plugin") {
    const std::size_t alloc_bytes =
        static_cast<std::size_t>(number(argc > 2 ? argv[2] : "0"));
    const char* path = argc > 3 ? argv[3] : nullptr;
    const std::uint64_t file_bytes = number(argc > 4 ? argv[4] : "0");
    return speak_protocol(alloc_bytes, path, file_bytes);
  }
  return 1;
}

#endif
