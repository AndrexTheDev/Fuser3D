// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the file-system and network isolation: what a plugin may reach.
//
// A test that asks a function "would you have denied this" proves that a branch was taken. These
// tests fork, put the policy in force in the child, and then *do* the thing: open a file that is not
// in the allowlist, create one outside the scratch directory, call `socket()`. The parent does the
// same three operations first, unconfined - so a denial cannot be an accident of a missing file or a
// machine without a network stack. That control is the difference between this and a mock.
//
// The second half starts a real, dynamically linked plugin (`plugin_echo`) under a real policy. That
// is the test the runtime path list exists for: an allowlist that forgets `/lib` produces a plugin
// that dies in the loader, and the failure looks like a broken plugin rather than a broken policy.

#include "../plugins/isolation.h"
#include "../plugins/pipe.h"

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
#else
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <ctime>
#endif

using sculper::plugins::apply_isolation;
using sculper::plugins::default_plugin_policy;
using sculper::plugins::isolation_available;
using sculper::plugins::isolation_mechanism;
using sculper::plugins::IsolationReport;
using sculper::plugins::PipeTransport;
using sculper::plugins::runtime_paths;
using sculper::plugins::SandboxPolicy;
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

void note(const std::string& text) { std::printf("  note: %s\n", text.c_str()); }

// ---------------------------------------------------------------------------------------------
// The policy itself, on every platform
// ---------------------------------------------------------------------------------------------

void test_a_default_policy_asks_for_nothing() {
  const SandboxPolicy none;
  // The spawn paths that existed before isolation keep working unchanged: a default-constructed
  // policy is an opt-out, and the opt-in is one call.
  CHECK(!none.asks_for_anything());

  SandboxPolicy network_only;
  network_only.deny_network = true;
  CHECK(network_only.asks_for_anything());

  SandboxPolicy files;
  files.read_only_paths.push_back("/etc");
  CHECK(files.asks_for_anything());

  SandboxPolicy writable;
  writable.deny_network = false;
  writable.read_write_paths.push_back("/tmp");
  CHECK(writable.asks_for_anything());
  CHECK(writable.require);  // the safe default: no isolation, no plugin
}

void test_the_runtime_list_is_short_and_says_why() {
  const std::vector<std::string> paths = runtime_paths();
  CHECK(!paths.empty());
  bool has_lib = false;
  bool has_cache = false;
  for (const std::string& path : paths) {
    CHECK(!path.empty());
    CHECK(path.front() == '/');
    if (path == "/lib" || path == "/usr/lib") has_lib = true;
    if (path == "/etc/ld.so.cache") has_cache = true;
  }
  CHECK(has_lib);    // the loader, or nothing starts
  CHECK(has_cache);  // the resolver, or every dlopen is a filesystem walk
}

void test_no_policy_is_reported_as_no_policy() {
  // The sentence the host logs when nothing was asked for. Empty would read as "isolated".
  CHECK(!isolation_mechanism().empty());
  if (!isolation_available()) {
    note("no isolation on this platform: " + isolation_mechanism());
    IsolationReport report;
    SandboxPolicy policy;
    policy.read_only_paths.push_back("/etc");
    CHECK(!apply_isolation(policy, &report));
    CHECK(!report.ok);
    CHECK(!report.files);
    CHECK(!report.network);
    CHECK(report.error.find("not available") != std::string::npos);
    CHECK(report.mechanism == isolation_mechanism());

    // ...and a policy that asks for nothing is still accepted, on every platform.
    IsolationReport empty;
    CHECK(apply_isolation(SandboxPolicy{}, &empty));
    CHECK(empty.ok);
  } else {
    note("isolation available: " + isolation_mechanism());
  }
}

#if !defined(_WIN32)

// ---------------------------------------------------------------------------------------------
// The POSIX harness: a real child that really tries
// ---------------------------------------------------------------------------------------------

std::string g_allowed_dir;
std::string g_allowed_file;
std::string g_denied_file;
std::string g_base_dir;
std::string g_scratch_dir;

std::string read_all(int fd) {
  std::string text;
  char buffer[256];
  for (;;) {
    const ssize_t got = ::read(fd, buffer, sizeof(buffer));
    if (got <= 0) break;
    text.append(buffer, static_cast<std::size_t>(got));
  }
  return text;
}

bool write_text(const std::string& path, const std::string& text) {
  const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return false;
  const ssize_t written = ::write(fd, text.data(), text.size());
  ::close(fd);
  return written == static_cast<ssize_t>(text.size());
}

bool readable(const std::string& path) {
  const int fd = ::open(path.c_str(), O_RDONLY);
  if (fd < 0) return false;
  ::close(fd);
  return true;
}

bool creatable(const std::string& path) {
  const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return false;
  ::close(fd);
  return true;
}

bool socket_open() {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return false;
  ::close(fd);
  return true;
}

/// What the child tried, as a bit set: 0 means "the policy did exactly what it promised".
enum Probe : int {
  kDeniedFileWasReadable = 1 << 0,
  kOutsideFileWasCreatable = 1 << 1,
  kScratchFileWasNotCreatable = 1 << 2,
  kAllowedFileWasNotReadable = 1 << 3,
  kSocketWasOpenable = 1 << 4,
  kNetworkWasDenied = 1 << 5,
};

struct Child {
  int code = -1;
  std::string message;
};

/// Forks, applies `policy` in the child, runs `body` in the child, and reports the exit code plus
/// whatever the child wrote to its status pipe (the apply error, if it failed).
Child in_child(const SandboxPolicy& policy, int (*body)()) {
  Child child;
  int status[2] = {-1, -1};
  if (::pipe(status) != 0) return child;
  ::fcntl(status[1], F_SETFD, FD_CLOEXEC);
  const pid_t pid = ::fork();
  if (pid < 0) {
    ::close(status[0]);
    ::close(status[1]);
    return child;
  }
  if (pid == 0) {
    ::close(status[0]);
    IsolationReport report;
    if (!apply_isolation(policy, &report)) {
      const std::string message = report.error;
      const ssize_t ignored = ::write(status[1], message.data(), message.size());
      (void)ignored;
      ::_exit(90);
    }
    ::_exit(body());
  }
  ::close(status[1]);
  child.message = read_all(status[0]);
  ::close(status[0]);
  int code = 0;
  ::waitpid(pid, &code, 0);
  child.code = WIFEXITED(code) ? WEXITSTATUS(code) : -WTERMSIG(code);
  return child;
}

int probe_under_the_policy() {
  int failures = 0;
  if (readable(g_denied_file)) failures |= kDeniedFileWasReadable;
  if (creatable(g_base_dir + "/escaped.txt")) failures |= kOutsideFileWasCreatable;
  if (!creatable(g_scratch_dir + "/inside.txt")) failures |= kScratchFileWasNotCreatable;
  if (!readable(g_allowed_file)) failures |= kAllowedFileWasNotReadable;
  if (socket_open()) failures |= kSocketWasOpenable;
  return failures;
}

int probe_with_network_allowed() {
  int failures = 0;
  if (!socket_open()) failures |= kNetworkWasDenied;
  if (creatable(g_scratch_dir + "/network.txt")) return failures;
  return failures | kScratchFileWasNotCreatable;
}

void make_directories() {
  char template_path[] = "/tmp/sculper-isolation-XXXXXX";
  const char* created = ::mkdtemp(template_path);
  if (created == nullptr) {
    note("mkdtemp failed - skipping the forked tests");
    return;
  }
  g_base_dir = created;
  g_allowed_dir = g_base_dir + "/allowed";
  g_scratch_dir = g_base_dir + "/scratch";
  g_allowed_file = g_allowed_dir + "/readable.txt";
  g_denied_file = g_base_dir + "/secret.txt";
  ::mkdir(g_allowed_dir.c_str(), 0700);
  ::mkdir(g_scratch_dir.c_str(), 0700);
  write_text(g_allowed_file, "a plugin may read this");
  write_text(g_denied_file, "a plugin may not read this");
}

void remove_directories() {
  if (g_base_dir.empty()) return;
  ::unlink((g_allowed_file).c_str());
  ::unlink((g_denied_file).c_str());
  ::unlink((g_base_dir + "/escaped.txt").c_str());
  ::unlink((g_scratch_dir + "/inside.txt").c_str());
  ::unlink((g_scratch_dir + "/network.txt").c_str());
  ::rmdir(g_allowed_dir.c_str());
  ::rmdir(g_scratch_dir.c_str());
  ::rmdir(g_base_dir.c_str());
}

void test_the_control_runs_unconfined() {
  if (g_base_dir.empty()) return;
  // Without this the denials below would prove nothing: a file that does not exist is also "denied",
  // and a machine without a network stack also fails `socket()`.
  CHECK(readable(g_denied_file));
  CHECK(creatable(g_base_dir + "/escaped.txt"));
  CHECK(socket_open());
  ::unlink((g_base_dir + "/escaped.txt").c_str());
}

void test_the_allowlist_is_what_the_kernel_enforces() {
  if (g_base_dir.empty()) return;
  if (!isolation_available()) {
    note("no isolation on this kernel - the forked probes are skipped, not weakened");
    return;
  }

  SandboxPolicy policy;
  policy.read_only_paths.push_back(g_allowed_dir);
  policy.read_write_paths.push_back(g_scratch_dir);
  policy.deny_network = true;

  const Child child = in_child(policy, probe_under_the_policy);
  if (child.code != 0) {
    std::printf("  note: the isolated child reported %d (%s)\n", child.code, child.message.c_str());
  }
  CHECK(child.code == 0);
  // Each of the five expectations is worth an assertion of its own, so a failure names the hole
  // instead of printing a number.
  constexpr int kExpected = 0;
  CHECK((child.code & kDeniedFileWasReadable) == kExpected);
  CHECK((child.code & kOutsideFileWasCreatable) == kExpected);
  CHECK((child.code & kScratchFileWasNotCreatable) == kExpected);
  CHECK((child.code & kAllowedFileWasNotReadable) == kExpected);
  CHECK((child.code & kSocketWasOpenable) == kExpected);
}

void test_network_can_be_left_open_on_purpose() {
  if (g_base_dir.empty()) return;
  if (!isolation_available()) return;

  SandboxPolicy policy;
  policy.read_only_paths.push_back(g_allowed_dir);
  policy.read_write_paths.push_back(g_scratch_dir);
  policy.deny_network = false;  // the file half stays, the socket half goes

  const Child child = in_child(policy, probe_with_network_allowed);
  if (child.code != 0) {
    std::printf("  note: the child with sockets reported %d (%s)\n", child.code, child.message.c_str());
  }
  // A control the other way round: the denial above is the filter, not a machine without sockets.
  CHECK((child.code & kNetworkWasDenied) == 0);
  CHECK((child.code & kScratchFileWasNotCreatable) == 0);
}

void test_a_path_that_does_not_exist_is_refused_before_the_plugin_runs() {
  if (g_base_dir.empty()) return;
  if (!isolation_available()) return;

  SandboxPolicy policy;
  policy.read_only_paths.push_back(g_base_dir + "/does-not-exist");
  const Child child = in_child(policy, probe_under_the_policy);
  CHECK(child.code == 90);  // the child refused to go on
  CHECK(child.message.find("does-not-exist") != std::string::npos);
  CHECK(child.message.find("no such path") != std::string::npos);
}

// ---------------------------------------------------------------------------------------------
// A real plugin under a real policy
// ---------------------------------------------------------------------------------------------

std::string executable_path(const char* name) {
  const std::string binary(name);
  std::vector<std::string> candidates = {"./" + binary, "./build/" + binary, "../" + binary};
  if (g_argv0 != nullptr) {
    const std::string self(g_argv0);
    const std::size_t slash = self.find_last_of('/');
    if (slash != std::string::npos) {
      candidates.insert(candidates.begin(), self.substr(0, slash + 1) + binary);
    }
  }
  for (const std::string& candidate : candidates) {
    if (::access(candidate.c_str(), X_OK) == 0) return candidate;
  }
  return std::string();
}

void test_a_real_plugin_starts_under_the_default_policy() {
  const std::string program = executable_path("plugin_echo");
  if (program.empty()) {
    note("plugin_echo not found next to the test - skipping the spawn tests");
    return;
  }
  if (!isolation_available()) {
    note("no isolation on this kernel - the spawn test is skipped");
    return;
  }
  const std::string directory = program.substr(0, program.find_last_of('/'));

  SandboxPolicy policy = default_plugin_policy(directory, g_scratch_dir);
  CHECK(policy.asks_for_anything());
  CHECK(!policy.read_only_paths.empty());

  std::vector<std::string> storage = {program};
  std::vector<char*> argv;
  for (std::string& text : storage) argv.push_back(text.data());
  argv.push_back(nullptr);
  SpawnResult spawned = PipeTransport::spawn(program.c_str(), argv.data(), {}, policy);
  if (spawned.transport == nullptr) {
    std::printf("  note: spawn failed: %s\n", spawned.error.c_str());
  }
  CHECK(spawned.transport != nullptr);
  CHECK(spawned.isolation.ok);
  CHECK(spawned.isolation.files);
  CHECK(spawned.isolation.network);
  CHECK(spawned.isolation.mechanism.find("landlock") != std::string::npos);
  if (spawned.transport != nullptr) {
    // It runs, it is not dead on arrival: the loader found its libraries through the allowlist.
    CHECK(spawned.transport->alive());
    spawned.transport->stop(2000);
  }
}

void test_a_policy_without_the_loader_kills_the_start() {
  const std::string program = executable_path("plugin_echo");
  if (program.empty() || !isolation_available()) return;

  // Only the scratch directory: the plugin's own binary is added by `spawn` (or the exec would be
  // impossible to observe), but `/lib` is not, so the loader cannot map libc and the exec fails.
  SandboxPolicy policy;
  policy.read_write_paths.push_back(g_scratch_dir);
  std::vector<std::string> storage = {program};
  std::vector<char*> argv;
  for (std::string& text : storage) argv.push_back(text.data());
  argv.push_back(nullptr);
  SpawnResult spawned = PipeTransport::spawn(program.c_str(), argv.data(), {}, policy);
  CHECK(spawned.transport == nullptr);
  CHECK(!spawned.error.empty());
  CHECK(!spawned.isolation.ok);
  if (spawned.transport == nullptr) {
    std::printf("  note: without the loader the start fails with: %s\n", spawned.error.c_str());
  }
}

void test_a_plugin_without_a_policy_is_not_isolated_and_says_so() {
  const std::string program = executable_path("plugin_echo");
  if (program.empty()) return;
  std::vector<std::string> storage = {program};
  std::vector<char*> argv;
  for (std::string& text : storage) argv.push_back(text.data());
  argv.push_back(nullptr);
  SpawnResult spawned = PipeTransport::spawn(program.c_str(), argv.data(), {});
  CHECK(spawned.transport != nullptr);
  CHECK(spawned.isolation.ok);  // nothing was asked for, so nothing is missing
  CHECK(!spawned.isolation.files);
  CHECK(!spawned.isolation.network);
  if (spawned.transport != nullptr) spawned.transport->stop(2000);
}

#else  // _WIN32

void test_windows_refuses_a_policy_with_a_sentence() {
  // No fork on Windows, so the probes above have no counterpart: what is claimed here is exactly
  // what the platform does, which is "refuse, and say why".
  SandboxPolicy policy;
  policy.read_only_paths.push_back("C:\\");
  IsolationReport report;
  CHECK(!apply_isolation(policy, &report));
  CHECK(report.error.find("AppContainer") != std::string::npos);
  CHECK(report.mechanism.find("job object") != std::string::npos);
  CHECK(!isolation_available());
}

#endif  // _WIN32

void run_all() {
  test_a_default_policy_asks_for_nothing();
  test_the_runtime_list_is_short_and_says_why();
  test_no_policy_is_reported_as_no_policy();
#if !defined(_WIN32)
  make_directories();
  test_the_control_runs_unconfined();
  test_the_allowlist_is_what_the_kernel_enforces();
  test_network_can_be_left_open_on_purpose();
  test_a_path_that_does_not_exist_is_refused_before_the_plugin_runs();
  test_a_real_plugin_starts_under_the_default_policy();
  test_a_policy_without_the_loader_kills_the_start();
  test_a_plugin_without_a_policy_is_not_isolated_and_says_so();
  remove_directories();
#else
  test_windows_refuses_a_policy_with_a_sentence();
#endif
}

}  // namespace

int main(int argc, char** argv) {
  std::printf("plugin isolation\n");
  g_argv0 = argc > 0 ? argv[0] : nullptr;
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
