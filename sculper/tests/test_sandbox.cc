// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the sandbox: a plugin that tries to cost more than it is allowed to.
//
// The subject is a real program (`plugin_greedy`) that really allocates, really writes and really
// spins. Each mode exits with a code that means "the kernel refused": 42 for memory, 43 for files,
// 44 for descriptors, and a signal for CPU. A sandbox tested with a mock that returns false would
// prove that a function was called, which is not the claim - the claim is that the kernel stops the
// process.
//
// Under the sanitizers two sub-tests are skipped on purpose: ASan reserves terabytes of *virtual*
// address space for its shadow, so an address-space limit would kill the runtime instead of the
// plugin, and its own descriptors make a descriptor limit meaningless. Both are reported, not
// silently dropped.

#include "../plugins/pipe.h"
#include "../plugins/sandbox.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <io.h>
#else
#include <ctime>
#include <sys/stat.h>
#include <unistd.h>
#endif

using sculper::plugins::apply_sandbox;
using sculper::plugins::CallId;
using sculper::plugins::CallOutcome;
using sculper::plugins::default_plugin_limits;
using sculper::plugins::Host;
using sculper::plugins::HostLimits;
using sculper::plugins::kManifestBytes;
using sculper::plugins::PipePlugin;
using sculper::plugins::PipeTransport;
using sculper::plugins::PluginManifest;
using sculper::plugins::RequestType;
using sculper::plugins::sandbox_limit_name;
using sculper::plugins::sandbox_supported;
using sculper::plugins::SandboxLimits;
using sculper::plugins::SpawnResult;

namespace {

const char* g_argv0 = nullptr;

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

#if !defined(_WIN32)
/// Whether this binary is built with a sanitizer. Both subtests that set an address-space or a
/// descriptor limit are meaningless then - the sanitizer runtime needs both. (Windows has neither
/// subtest, so the constant would be unused there.)
#if defined(__SANITIZE_ADDRESS__)
constexpr bool kSanitized = true;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
constexpr bool kSanitized = true;
#else
constexpr bool kSanitized = false;
#endif
#else
constexpr bool kSanitized = false;
#endif
#endif  // !defined(_WIN32)

// ---------------------------------------------------------------------------------------------
// The policy
// ---------------------------------------------------------------------------------------------

void test_the_policy_refuses_values_that_would_break_the_child() {
  SandboxLimits broken;
  broken.address_space_bytes = 1024;           // no process runs in a kilobyte
  broken.cpu_seconds = 100000;
  broken.file_bytes = 1;
  broken.open_files = 1;
  const SandboxLimits sane = broken.sane();
  CHECK(sane.address_space_bytes == 8ull * 1024 * 1024);
  CHECK(sane.cpu_seconds == 3600);
  CHECK(sane.file_bytes == 64ull * 1024);
  CHECK(sane.open_files == 8);

  SandboxLimits huge;
  huge.address_space_bytes = 1024ull * 1024 * 1024 * 1024;  // a terabyte
  huge.cpu_seconds = 0;
  huge.file_bytes = 1024ull * 1024 * 1024 * 1024;
  huge.open_files = 1000000;
  CHECK(huge.sane().address_space_bytes == 64ull * 1024 * 1024 * 1024);
  CHECK(huge.sane().cpu_seconds == 0);  // zero stays zero: no limit is a valid choice
  CHECK(huge.sane().file_bytes == 8ull * 1024 * 1024 * 1024);
  CHECK(huge.sane().open_files == 65536);

  // A sane policy is left alone.
  SandboxLimits fine;
  fine.address_space_bytes = 512ull * 1024 * 1024;
  fine.cpu_seconds = 30;
  fine.file_bytes = 16ull * 1024 * 1024;
  fine.open_files = 64;
  const SandboxLimits untouched = fine.sane();
  CHECK(untouched.address_space_bytes == fine.address_space_bytes);
  CHECK(untouched.cpu_seconds == fine.cpu_seconds);
  CHECK(untouched.file_bytes == fine.file_bytes);
  CHECK(untouched.open_files == fine.open_files);
}

void test_nothing_limited_is_said_out_loud() {
  SandboxLimits none;
  CHECK(!none.limits_anything());
  none.open_files = 16;
  CHECK(none.limits_anything());

  // The default a plugin actually gets: no address-space or CPU limit, but bounded files and
  // descriptors. A plugin that silently eats the disk is not a plugin anybody installs twice.
  const SandboxLimits standard = default_plugin_limits();
  CHECK(standard.address_space_bytes == 0);
  CHECK(standard.cpu_seconds == 0);
  CHECK(standard.file_bytes == 64ull * 1024 * 1024);
  CHECK(standard.open_files == 256);
  CHECK(standard.limits_anything());
  CHECK(standard.sane().file_bytes == standard.file_bytes);

  for (int index = 0; index < 4; ++index) {
    const char* name = sandbox_limit_name(index);
    CHECK(name != nullptr && std::strlen(name) > 0);
    for (int other = index + 1; other < 4; ++other) {
      CHECK(std::strcmp(name, sandbox_limit_name(other)) != 0);
    }
  }
  CHECK(std::strcmp(sandbox_limit_name(99), "unknown") == 0);
}

// ---------------------------------------------------------------------------------------------
// The harness both platforms share
// ---------------------------------------------------------------------------------------------

void nap_millis(int millis) {
#if defined(_WIN32)
  ::Sleep(static_cast<DWORD>(millis));
#else
  struct timespec request;
  request.tv_sec = millis / 1000;
  request.tv_nsec = static_cast<long>(millis % 1000) * 1000000L;
  ::nanosleep(&request, &request);
#endif
}

char** argv_of(std::vector<std::string>& storage) {
  static std::vector<char*> pointers;
  pointers.clear();
  for (std::string& text : storage) pointers.push_back(text.data());
  pointers.push_back(nullptr);
  return pointers.data();
}

/// Waits for the child to end, or returns -100 when the test itself failed to see an ending.
int wait_for_exit(PipeTransport& transport, int limit_ms) {
  for (int waited = 0; waited < limit_ms; ++waited) {
    if (!transport.alive()) return transport.exit_code();
    nap_millis(1);
  }
  return -100;
}

std::string env_value(const char* name) {
#if defined(_MSC_VER)
  char* buffer = nullptr;
  std::size_t size = 0;
  if (::_dupenv_s(&buffer, &size, name) == 0 && buffer != nullptr) {
    const std::string value(buffer);
    std::free(buffer);
    return value;
  }
  return std::string();
#else
  const char* value = std::getenv(name);
  return value != nullptr ? std::string(value) : std::string();
#endif
}

bool executable_file(const std::string& path) {
#if defined(_WIN32)
  return ::_access(path.c_str(), 0) == 0;
#else
  return ::access(path.c_str(), X_OK) == 0;
#endif
}

std::string executable_path(const char* name, const char* argv0) {
  const std::string override_name = std::string("SCULPER_") + (std::strcmp(name, "plugin_greedy") == 0
                                                                  ? "PLUGIN_GREEDY"
                                                                  : "PLUGIN_ECHO");
  const std::string from_env = env_value(override_name.c_str());
  if (!from_env.empty()) return from_env;
#if defined(_WIN32)
  const std::string binary = std::string(name) + ".exe";
#else
  const std::string binary = name;
#endif
  std::vector<std::string> candidates = {"./" + binary, "./build/" + binary, "../" + binary};
  if (argv0 != nullptr) {
    const std::string self(argv0);
    const std::size_t slash = self.find_last_of("/\\");
    if (slash != std::string::npos) {
      candidates.insert(candidates.begin(), self.substr(0, slash + 1) + binary);
    }
  }
  for (const std::string& candidate : candidates) {
    if (executable_file(candidate)) return candidate;
  }
  return std::string();
}

#if defined(_WIN32)

// ---------------------------------------------------------------------------------------------
// Windows: the job object, not a mock
// ---------------------------------------------------------------------------------------------
//
// The POSIX tests ask the kernel for rlimits and watch what it does. These do the same through the
// job object - and the ones they cannot do are missing on purpose rather than faked: a Windows job
// has no file-size and no handle-count limit, and `sandbox_can_express` is the function that says so.

/// The greedy program, or an empty string with a note. Every test below starts with it, and a test
/// that silently runs zero checks is the failure mode this project keeps trying not to have.
std::string greedy_program() {
  const std::string program = executable_path("plugin_greedy", g_argv0);
  if (program.empty()) {
    std::printf("  note: plugin_greedy.exe not found next to the test - skipping the job tests\n");
  }
  return program;
}

SpawnResult start_greedy(const std::string& program, std::vector<std::string>& arguments,
                         const SandboxLimits& limits) {
  return PipeTransport::spawn(program.c_str(), argv_of(arguments), limits);
}

void test_a_job_object_refuses_more_memory_than_its_budget() {
  const std::string program = greedy_program();
  if (program.empty()) return;

  // Control: 64 MiB with no job at all has to succeed, or the limited case would prove nothing.
  {
    std::vector<std::string> args = {program, "alloc", "67108864"};
    SpawnResult spawned = start_greedy(program, args, SandboxLimits{});
    CHECK(spawned.transport != nullptr);
    if (spawned.transport != nullptr) {
      CHECK(wait_for_exit(*spawned.transport, 30000) == 0);
    }
  }

  // 64 MiB inside a 128 MiB job: the budget is not an obstacle for work that fits.
  {
    SandboxLimits limits;
    limits.address_space_bytes = 128ull * 1024 * 1024;
    std::vector<std::string> args = {program, "alloc", "67108864"};
    SpawnResult spawned = start_greedy(program, args, limits);
    CHECK(spawned.transport != nullptr);
    CHECK(spawned.limits_applied);  // memory is the one thing a job says exactly
    if (spawned.transport != nullptr) {
      CHECK(wait_for_exit(*spawned.transport, 30000) == 0);
    }
  }

  // 256 MiB inside the same job: the allocation fails and the program reports it, exactly as it does
  // under RLIMIT_AS on the other platform - with one honest difference, which is in sandbox_win.cc:
  // a job counts committed memory, not reserved address space.
  {
    SandboxLimits limits;
    limits.address_space_bytes = 128ull * 1024 * 1024;
    std::vector<std::string> args = {program, "alloc", "268435456"};
    SpawnResult spawned = start_greedy(program, args, limits);
    CHECK(spawned.transport != nullptr);
    if (spawned.transport != nullptr) {
      const int code = wait_for_exit(*spawned.transport, 30000);
      if (code != 42) std::printf("  note: the greedy program exited %d instead of 42\n", code);
      CHECK(code == 42);
    }
  }
}

void test_a_job_object_ends_a_plugin_that_spins() {
  const std::string program = greedy_program();
  if (program.empty()) return;

  SandboxLimits limits;
  limits.cpu_seconds = 1;
  std::vector<std::string> args = {program, "cpu"};
  SpawnResult spawned = start_greedy(program, args, limits);
  CHECK(spawned.transport != nullptr);
  CHECK(spawned.limits_applied);
  if (spawned.transport == nullptr) return;

  const int code = wait_for_exit(*spawned.transport, 30000);
  // The job ends the process when its user-mode time is gone; which code it leaves behind is the
  // platform's business, the ending is the claim.
  std::printf("  note: the spinning plugin ended with exit code %d\n", code);
  CHECK(code != -100);
  CHECK(!spawned.transport->alive());
}

void test_a_plugin_cannot_start_a_helper() {
  const std::string program = greedy_program();
  if (program.empty()) return;

  // Control: without a job the same helper starts, so the refusal below is the job and not the test.
  {
    std::vector<std::string> args = {program, "spawn", program};
    SpawnResult spawned = start_greedy(program, args, SandboxLimits{});
    CHECK(spawned.transport != nullptr);
    if (spawned.transport != nullptr) {
      CHECK(wait_for_exit(*spawned.transport, 30000) == 0);
    }
  }

  // Inside a job that allows exactly one process, the helper is refused by the kernel. This is the
  // hole a sandbox without an active-process limit leaves open: box the parent, and the child it
  // starts is free.
  {
    SandboxLimits limits;
    limits.cpu_seconds = 30;  // any limit at all puts the plugin in a job
    std::vector<std::string> args = {program, "spawn", program};
    SpawnResult spawned = start_greedy(program, args, limits);
    CHECK(spawned.transport != nullptr);
    if (spawned.transport != nullptr) {
      const int code = wait_for_exit(*spawned.transport, 30000);
      if (code != 46) std::printf("  note: the helper started (exit %d\n", code);
      CHECK(code == 46);
    }
  }
}

void test_the_limits_windows_cannot_express_are_reported() {
  const std::string program = greedy_program();
  if (program.empty()) return;

  // A file-size limit is a request Windows cannot honour. The plugin still starts - refusing every
  // plugin that asks for the default limits would be worse - but `limits_applied` says false, so a
  // supervisor cannot believe in a limit it does not have.
  SandboxLimits limits;
  limits.file_bytes = 1024 * 1024;
  std::vector<std::string> args = {program, "alloc", "0"};
  SpawnResult spawned = start_greedy(program, args, limits);
  CHECK(spawned.transport != nullptr);
  CHECK(!spawned.limits_applied);
  if (spawned.transport != nullptr) {
    CHECK(wait_for_exit(*spawned.transport, 30000) == 0);
  }

  // The default limits ask for 64 MiB of files and 256 descriptors: neither exists here, so the
  // answer for the defaults is the same "no" - which is the truth the caller needs to hear.
  CHECK(!sculper::plugins::sandbox_can_express(default_plugin_limits()));
  SandboxLimits only_memory;
  only_memory.address_space_bytes = 64ull * 1024 * 1024;
  CHECK(sculper::plugins::sandbox_can_express(only_memory));
}

#else

std::string temp_path(const char* suffix) {
  return "/tmp/sculper_sandbox_" + std::to_string(static_cast<int>(::getpid())) + "_" + suffix;
}

void test_a_plugin_that_allocates_without_end_is_refused() {
  const std::string program = executable_path("plugin_greedy", g_argv0);
  if (program.empty()) {
    std::printf("  note: plugin_greedy not found next to the test - skipping the sandbox tests\n");
    return;
  }

  // Control: the same allocation without a limit must succeed, or the test would prove nothing.
  {
    std::vector<std::string> args = {program, "alloc", "67108864"};  // 64 MiB
    SpawnResult spawned = PipeTransport::spawn(program.c_str(), argv_of(args));
    CHECK(spawned.transport != nullptr);
    if (spawned.transport != nullptr) {
      CHECK(spawned.error.empty());
      CHECK(wait_for_exit(*spawned.transport, 15000) == 0);
    }
  }

  if (kSanitized) {
    std::printf("  note: address-space limit skipped - the sanitizer reserves terabytes of shadow\n");
    return;
  }
#if defined(__APPLE__)
  // macOS reserves the dyld shared cache (gigabytes of address space) before main runs, so a limit
  // this small kills the loader rather than the allocation. Not testable here, and not claimed.
  std::printf("  note: address-space limit skipped on macOS - dyld needs gigabytes before main\n");
  return;
#endif

  // A budget a plugin can actually live in: 256 MiB. A 64 MiB allocation has to succeed inside it -
  // a limit that breaks working code is a bug report, not a safety feature.
  {
    SandboxLimits limits;
    limits.address_space_bytes = 256ull * 1024 * 1024;
    std::vector<std::string> args = {program, "alloc", "67108864"};
    SpawnResult spawned = PipeTransport::spawn(program.c_str(), argv_of(args), limits);
    CHECK(spawned.transport != nullptr);
    if (spawned.transport != nullptr) {
      CHECK(wait_for_exit(*spawned.transport, 15000) == 0);
    }
  }

  // And the same budget refuses a request that does not fit: a gigabyte of address space against
  // 256 MiB. Nothing is touched, because the reservation itself is what the kernel counts - the test
  // costs no memory, only the answer.
  {
    SandboxLimits limits;
    limits.address_space_bytes = 256ull * 1024 * 1024;
    std::vector<std::string> args = {program, "reserve", "1073741824"};
    SpawnResult spawned = PipeTransport::spawn(program.c_str(), argv_of(args), limits);
    CHECK(spawned.transport != nullptr);
    if (spawned.transport != nullptr) {
      const int code = wait_for_exit(*spawned.transport, 15000);
      if (code != 42) {
        std::printf("  note: the child exited %d instead of 42 (127 means under the limit it could not\n"
                    "        even exec - the budget was smaller than the dynamic loader)\n", code);
      }
      CHECK(code == 42);
    }
  }

  // The clamp itself is arithmetic, and it is checked where arithmetic belongs: in the policy test.
  {
    SandboxLimits tiny;
    tiny.address_space_bytes = 1024;
    CHECK(tiny.sane().address_space_bytes == 8ull * 1024 * 1024);
  }
}

void test_a_plugin_cannot_write_a_file_bigger_than_its_budget() {
  const std::string program = executable_path("plugin_greedy", g_argv0);
  if (program.empty()) return;
  const std::string path = temp_path("file.bin");
  ::unlink(path.c_str());

  SandboxLimits limits;
  limits.file_bytes = 1024ull * 1024;  // 1 MiB
  std::vector<std::string> args = {program, "file", path, "4194304"};  // 4 MiB
  SpawnResult spawned = PipeTransport::spawn(program.c_str(), argv_of(args), limits);
  CHECK(spawned.transport != nullptr);
  if (spawned.transport != nullptr) {
    CHECK(wait_for_exit(*spawned.transport, 15000) == 43);  // the write was refused, not ignored
  }
  struct stat info;
  CHECK(::stat(path.c_str(), &info) == 0);
  CHECK(info.st_size == static_cast<off_t>(1024 * 1024));  // exactly the budget, not one byte more
  ::unlink(path.c_str());
}

void test_a_plugin_cannot_open_more_files_than_its_budget() {
  const std::string program = executable_path("plugin_greedy", g_argv0);
  if (program.empty()) return;
  if (kSanitized) {
    std::printf("  note: descriptor limit skipped - the sanitizer runtime holds descriptors too\n");
    return;
  }
  SandboxLimits limits;
  limits.open_files = 32;
  std::vector<std::string> args = {program, "fds", "200"};
  SpawnResult spawned = PipeTransport::spawn(program.c_str(), argv_of(args), limits);
  CHECK(spawned.transport != nullptr);
  if (spawned.transport != nullptr) {
    CHECK(wait_for_exit(*spawned.transport, 15000) == 44);
  }
  // With no budget the same program opens a hundred descriptors and exits cleanly. A hundred and not
  // two hundred, because the runner's own default for this process is part of the control case.
  std::vector<std::string> fine = {program, "fds", "100"};
  SpawnResult generous = PipeTransport::spawn(program.c_str(), argv_of(fine));
  CHECK(generous.transport != nullptr);
  if (generous.transport != nullptr) {
    CHECK(wait_for_exit(*generous.transport, 15000) == 0);
  }
}

void test_a_plugin_that_spins_forever_is_killed_by_its_cpu_budget() {
  const std::string program = executable_path("plugin_greedy", g_argv0);
  if (program.empty()) return;
  SandboxLimits limits;
  limits.cpu_seconds = 1;
  std::vector<std::string> args = {program, "cpu"};
  SpawnResult spawned = PipeTransport::spawn(program.c_str(), argv_of(args), limits);
  CHECK(spawned.transport != nullptr);
  if (spawned.transport == nullptr) return;
  const int code = wait_for_exit(*spawned.transport, 20000);
  // Killed by a signal, which is what RLIMIT_CPU does: the code is -1 once the process is gone.
  CHECK(code == -1);
  CHECK(!spawned.transport->alive());
}

class CountingSink : public sculper::plugins::ReplySink {
 public:
  void on_reply(CallId call, const std::uint8_t* payload, std::uint32_t bytes) override {
    (void)call;
    (void)payload;
    (void)bytes;
    ++finished;
    last_outcome = CallOutcome::kOk;
  }
  void on_failure(CallId call, CallOutcome reason) override {
    (void)call;
    ++finished;
    last_outcome = reason;
  }
  std::size_t finished = 0;
  CallOutcome last_outcome = CallOutcome::kPending;
};

void test_a_hostile_plugin_dies_alone() {
  const std::string program = executable_path("plugin_greedy", g_argv0);
  if (program.empty()) return;
  const std::string path = temp_path("hostile.bin");
  ::unlink(path.c_str());

  SandboxLimits sandbox;
  sandbox.file_bytes = 1024ull * 1024;  // 1 MiB; the plugin will try to write four

  PluginManifest expected;
  expected.version = sculper::plugins::ProtocolVersion{1, 1};
  expected.plugin_id = 0x6E33D001u;
  expected.capabilities.add(sculper::plugins::Capability::kGeometry);

  HostLimits limits;
  limits.call_timeout_ms = 30000;  // long enough that only the death can end the call
  PipePlugin plugin(program, expected, limits, sandbox);
  plugin.set_arguments({"plugin", "0", path, "4194304"});
  CountingSink sink;
  plugin.set_sink(&sink);
  CHECK(plugin.start());
  CHECK(plugin.alive());

  const std::vector<std::uint8_t> request = {1};
  const auto call = plugin.host()->call(RequestType::kAddMesh, request.data(), 1, 0);
  CHECK(call.valid());
  CHECK(plugin.busy());

  // The plugin kills itself writing the file; the host learns it from the closed pipe and ends the
  // call with "plugin gone" - not with a timeout, and not by hanging. The editor never saw a thing.
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
  while (plugin.alive() && std::chrono::steady_clock::now() < deadline) nap_millis(1);
  CHECK(!plugin.alive());
  plugin.pump(0, 1024);
  CHECK(sink.finished == 1);
  CHECK(sink.last_outcome == CallOutcome::kPluginGone);
  CHECK(plugin.host()->stats().timeouts == 0);
  ::unlink(path.c_str());
  plugin.stop();
}

#endif  // defined(_WIN32)

void run_all() {
  test_the_policy_refuses_values_that_would_break_the_child();
  test_nothing_limited_is_said_out_loud();
  CHECK(sandbox_supported());  // rlimits on POSIX, a job object on Windows
#if defined(_WIN32)
  test_a_job_object_refuses_more_memory_than_its_budget();
  test_a_job_object_ends_a_plugin_that_spins();
  test_a_plugin_cannot_start_a_helper();
  test_the_limits_windows_cannot_express_are_reported();
#else
  test_a_plugin_that_allocates_without_end_is_refused();
  test_a_plugin_cannot_write_a_file_bigger_than_its_budget();
  test_a_plugin_cannot_open_more_files_than_its_budget();
  test_a_plugin_that_spins_forever_is_killed_by_its_cpu_budget();
  test_a_hostile_plugin_dies_alone();
#endif
}

}  // namespace

int main(int argc, char** argv) {
  std::printf("plugin sandbox\n");
  g_argv0 = argc > 0 ? argv[0] : nullptr;
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
