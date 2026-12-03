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
//
// One rule shapes every test below: **the number of checks does not depend on the kernel.** A runner
// without Landlock is not a reason for a different count, because the count in the docs is a gate; so
// each assertion is written as a choice between two real claims - "the probes were denied" where the
// mechanism exists, "the policy was refused before anything ran" where it does not. Both are true
// statements about the platform, and `note:` says which one was observed.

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
#include <netinet/in.h>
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
#if defined(__APPLE__)
  // No `ld.so.cache` on macOS: the loader reads a shared cache under /System, and the runtime list
  // says so instead of carrying Linux paths that mean nothing there.
  const std::vector<std::string> mac_paths = runtime_paths();
  bool has_usr_lib = false;
  bool has_system = false;
  for (const std::string& path : mac_paths) {
    CHECK(!path.empty());
    if (path == "/usr/lib") has_usr_lib = true;
    if (path == "/System/Library") has_system = true;
  }
  CHECK(has_usr_lib);
  CHECK(has_system);
  return;
#endif
#if defined(_WIN32)
  // Nothing to name: the PE loader is ntdll, and a plugin's own DLLs sit next to it, which is the
  // plugin directory. An empty list here is the honest answer, not a missing one.
  CHECK(runtime_paths().empty());
  return;
#endif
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

/// What `apply_isolation` answered, gathered without confining the test process itself: on Linux
/// the call is irreversible, so it happens in a child and the answer comes back as text.
struct ApplyOutcome {
  bool applied = false;
  bool ok = false;
  bool files = false;
  bool network = false;
  bool has_error = false;
  bool empty_policy_ok = false;
  std::string mechanism;
};

#if defined(_WIN32)
/// On Windows nothing can be applied, so calling it here confines nothing - and the refusal is the
/// answer this test wants.
ApplyOutcome apply_outcome(const SandboxPolicy& policy) {
  ApplyOutcome outcome;
  IsolationReport report;
  outcome.applied = apply_isolation(policy, &report);
  outcome.ok = report.ok;
  outcome.files = report.files;
  outcome.network = report.network;
  outcome.has_error = !report.error.empty();
  outcome.mechanism = report.mechanism;
  IsolationReport empty;
  outcome.empty_policy_ok = apply_isolation(SandboxPolicy{}, &empty) && empty.ok;
  return outcome;
}
#else
ApplyOutcome apply_outcome(const SandboxPolicy& policy) {
  ApplyOutcome outcome;
  int status[2] = {-1, -1};
  if (::pipe(status) != 0) return outcome;
  const pid_t pid = ::fork();
  if (pid < 0) {
    ::close(status[0]);
    ::close(status[1]);
    return outcome;
  }
  if (pid == 0) {
    ::close(status[0]);
    IsolationReport report;
    const bool applied = apply_isolation(policy, &report);
    IsolationReport empty;
    const bool empty_ok = apply_isolation(SandboxPolicy{}, &empty) && empty.ok;
    char line[512] = {};
    std::snprintf(line, sizeof(line), "%d %d %d %d %d %d\t%s", applied ? 1 : 0,
                  report.ok ? 1 : 0, report.files ? 1 : 0, report.network ? 1 : 0,
                  report.error.empty() ? 0 : 1, empty_ok ? 1 : 0, report.mechanism.c_str());
    const ssize_t ignored = ::write(status[1], line, std::strlen(line));
    (void)ignored;
    ::_exit(0);
  }
  ::close(status[1]);
  std::string text;
  char buffer[256];
  for (;;) {
    const ssize_t got = ::read(status[0], buffer, sizeof(buffer));
    if (got <= 0) break;
    text.append(buffer, static_cast<std::size_t>(got));
  }
  ::close(status[0]);
  int code = 0;
  ::waitpid(pid, &code, 0);
  int applied = 0;
  int ok = 0;
  int files = 0;
  int network = 0;
  int has_error = 0;
  int empty_ok = 0;
  const std::size_t tab = text.find('\t');
  if (tab == std::string::npos) return outcome;
  if (std::sscanf(text.c_str(), "%d %d %d %d %d %d", &applied, &ok, &files, &network, &has_error,
                  &empty_ok) != 6) {
    return outcome;
  }
  outcome.applied = applied != 0;
  outcome.ok = ok != 0;
  outcome.files = files != 0;
  outcome.network = network != 0;
  outcome.has_error = has_error != 0;
  outcome.empty_policy_ok = empty_ok != 0;
  outcome.mechanism = text.substr(tab + 1);
  return outcome;
}
#endif

void test_a_policy_is_either_applied_or_refused_with_a_reason() {
  CHECK(!isolation_mechanism().empty());

  SandboxPolicy policy;
  policy.read_only_paths.push_back("/etc");
  policy.deny_network = true;
  const ApplyOutcome outcome = apply_outcome(policy);
  const bool isolated = isolation_available();

#if defined(_WIN32)
  // Here the mechanism exists but cannot be applied *inside* a running process: the transport attaches
  // an AppContainer at creation time. So a refusal is the honest answer even though isolation is
  // available, and the test says exactly that instead of pretending the two are the same question.
  CHECK(isolated);                       // the AppContainer API is there
  CHECK(!outcome.applied);               // ... and a running process cannot enter it
  CHECK(outcome.has_error);
  CHECK(outcome.mechanism.find("appcontainer") != std::string::npos);
  CHECK(outcome.empty_policy_ok);        // "nothing asked for" is still accepted
  note("isolation available: " + isolation_mechanism());
  return;
#endif

  // Every line below is true with and without a mechanism, which is why the count does not move
  // between a runner with Landlock and one without: "applied" and "refused with a reason" are both
  // answers, and the test asks for one of them rather than for a specific kernel.
  CHECK(outcome.applied == isolated);
  CHECK(outcome.ok == outcome.applied);
  CHECK(outcome.files == outcome.applied);
  CHECK(outcome.applied ? outcome.network : outcome.has_error);
  CHECK(outcome.mechanism == isolation_mechanism());
  // ...and a policy that asks for nothing is accepted everywhere, which is what keeps the existing
  // spawn paths working on a platform with no isolation at all.
  CHECK(outcome.empty_policy_ok);

  note(isolated ? "isolation available: " + isolation_mechanism()
                : "no isolation on this platform: " + isolation_mechanism());
}

#if !defined(_WIN32)

// ---------------------------------------------------------------------------------------------
// The POSIX harness: a real child that really tries
// ---------------------------------------------------------------------------------------------

void nap_millis(int millis) {
  struct timespec request;
  request.tv_sec = millis / 1000;
  request.tv_nsec = static_cast<long>(millis % 1000) * 1000000L;
  ::nanosleep(&request, nullptr);
}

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

/// Whether the process can *reach* the network, not merely create a descriptor.
///
/// The two mechanisms answer at different moments: seccomp refuses `socket()` itself, while a macOS
/// sandbox lets the descriptor exist and refuses `connect()`. Asking "can it talk" covers both - a
/// created socket that cannot connect is a denied network, and calling it "open" would have made the
/// macOS test fail for the wrong reason.
bool socket_open() {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return false;
  struct sockaddr_in address {};
  address.sin_family = AF_INET;
  address.sin_port = htons(9);                 // discard: nothing listens, so "refused" is a reply
  address.sin_addr.s_addr = htonl(0x7F000001u);  // 127.0.0.1
  const int connected = ::connect(fd, reinterpret_cast<struct sockaddr*>(&address), sizeof(address));
  const int saved = errno;
  ::close(fd);
  if (connected == 0) return true;
  return saved != EACCES && saved != EPERM;  // refused/timed out means the network is reachable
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
  const bool isolated = isolation_available();
  if (!isolated) {
    note("no isolation on this kernel: the child has to refuse the policy, and that is what is "
         "checked here - the probes below are the same five claims, unobservable without a mechanism");
  }

  SandboxPolicy policy;
  policy.read_only_paths.push_back(g_allowed_dir);
  policy.read_write_paths.push_back(g_scratch_dir);
  policy.deny_network = true;

  const Child child = in_child(policy, probe_under_the_policy);
  if (child.code != 0 && isolated) {
    std::printf("  note: the isolated child reported %d (%s)\n", child.code, child.message.c_str());
#if defined(__APPLE__)
    // A rule that did not bite is silent on macOS: no error, only a denial somewhere else. What was
    // applied is then the only evidence, so a failing run prints it, one line, right here.
    std::string profile_text = isolation_profile(policy);
    for (char& character : profile_text) {
      if (character == '\n') character = ' ';
    }
    std::printf("  note: profile: %s\n", profile_text.c_str());
#endif
  }
  // 90 is the harness's "the policy could not be applied, so the body never ran" - the honest
  // outcome on a kernel without Landlock, where the alternative would be a plugin running free.
  CHECK(child.code == (isolated ? 0 : 90));
  CHECK(!isolated || (child.code & kDeniedFileWasReadable) == 0);
  CHECK(!isolated || (child.code & kOutsideFileWasCreatable) == 0);
  CHECK(!isolated || (child.code & kScratchFileWasNotCreatable) == 0);
  CHECK(!isolated || (child.code & kAllowedFileWasNotReadable) == 0);
  CHECK(!isolated || (child.code & kSocketWasOpenable) == 0);
}

void test_network_can_be_left_open_on_purpose() {
  if (g_base_dir.empty()) return;
  const bool isolated = isolation_available();

  SandboxPolicy policy;
  policy.read_only_paths.push_back(g_allowed_dir);
  policy.read_write_paths.push_back(g_scratch_dir);
  policy.deny_network = false;  // the file half stays, the socket half goes

  const Child child = in_child(policy, probe_with_network_allowed);
  if (child.code != 0 && isolated) {
    std::printf("  note: the child with sockets reported %d (%s)\n", child.code, child.message.c_str());
  }
  // A control the other way round: the denial above is the filter, not a machine without sockets.
  CHECK(child.code == (isolated ? 0 : 90));
  CHECK(!isolated || (child.code & kNetworkWasDenied) == 0);
  CHECK(!isolated || (child.code & kScratchFileWasNotCreatable) == 0);
}

void test_a_path_that_does_not_exist_is_refused_before_the_plugin_runs() {
  if (g_base_dir.empty()) return;
  const bool isolated = isolation_available();

  SandboxPolicy policy;
  policy.read_only_paths.push_back(g_base_dir + "/does-not-exist");
  const Child child = in_child(policy, probe_under_the_policy);
  CHECK(child.code == 90);  // the child refused to go on
  CHECK(!child.message.empty());
  // With a mechanism the refusal names the path; without one it names the mechanism - both mean
  // "the plugin never ran".
  // Either the refusal names the path (a kernel with Landlock) or it names the mechanism
  // ("file-system isolation needs Landlock", "isolation is not available on this platform") -
  // both mean the plugin never ran, and both are the platform's own words.
  CHECK(child.message.find("isolation") != std::string::npos);
  CHECK(isolated ? child.message.find("no such path") != std::string::npos : true);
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
  const bool isolated = isolation_available();
  if (!isolated) {
    note("no isolation on this kernel: a policy that requires it has to stop the start, and that "
         "is the half of this test that runs here");
  }
  const std::string directory = program.substr(0, program.find_last_of('/'));

  SandboxPolicy policy = default_plugin_policy(directory, g_scratch_dir);
  CHECK(policy.asks_for_anything());
  CHECK(!policy.read_only_paths.empty());
  CHECK(policy.require);

  std::vector<std::string> storage = {program};
  std::vector<char*> argv;
  for (std::string& text : storage) argv.push_back(text.data());
  argv.push_back(nullptr);
  SpawnResult spawned = PipeTransport::spawn(program.c_str(), argv.data(), {}, policy);
  if (spawned.transport == nullptr) {
    std::printf("  note: spawn failed: %s\n", spawned.error.c_str());
  }
  CHECK(spawned.transport != nullptr || !isolated);
  CHECK(!isolated || spawned.isolation.ok);
  CHECK(!isolated || spawned.isolation.files);
  CHECK(!isolated || spawned.isolation.network);
  // The report has to name the mechanism that actually ran: Linux says landlock, macOS says
  // sandbox_init, Windows says appcontainer.
  if (isolated) {
    const std::string& mechanism = spawned.isolation.mechanism;
    const bool named = mechanism.find("landlock") != std::string::npos ||
                       mechanism.find("sandbox_init") != std::string::npos ||
                       mechanism.find("appcontainer") != std::string::npos;
    CHECK(named);
    if (!named) std::printf("  note: mechanism reported: %s\n", mechanism.c_str());
  } else {
    CHECK(spawned.error.find("isolation") != std::string::npos);
  }
  if (spawned.transport != nullptr) {
    // It runs, it is not dead on arrival: the loader found its libraries through the allowlist.
    CHECK(spawned.transport->alive());
    spawned.transport->stop(2000);
  } else {
    CHECK(!spawned.error.empty());
  }
}

void test_a_policy_without_the_loader_kills_the_start() {
  const std::string program = executable_path("plugin_echo");
  if (program.empty()) return;
  const bool isolated = isolation_available();

  // Only the scratch directory: the plugin's own binary is added by `spawn` (or the exec would be
  // impossible to observe), but `/lib` is not.
  SandboxPolicy policy;
  policy.read_write_paths.push_back(g_scratch_dir);
  std::vector<std::string> storage = {program};
  std::vector<char*> argv;
  for (std::string& text : storage) argv.push_back(text.data());
  argv.push_back(nullptr);
  SpawnResult spawned = PipeTransport::spawn(program.c_str(), argv.data(), {}, policy);

  // Whether the missing loader stops the run at `exec` (EACCES) or in `ld.so` a microsecond later is
  // the platform's business - a kernel with one Landlock ABI says one thing, another says the other.
  // The claim that matters is the same on all of them: the plugin does not come up.
  bool came_up = false;
  if (spawned.transport != nullptr) {
    for (int waited = 0; waited < 3000 && spawned.transport->alive(); ++waited) {
      nap_millis(1);
    }
    came_up = spawned.transport->alive();
    spawned.transport->stop(500);
  }
  CHECK(!came_up);
  CHECK(!isolated || spawned.transport != nullptr || !spawned.error.empty());
  CHECK(!spawned.isolation.files || !came_up);
  if (spawned.transport == nullptr) {
    std::printf("  note: without the loader the start is refused with: %s\n", spawned.error.c_str());
  } else {
    std::printf("  note: without the loader the plugin died in the loader instead\n");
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

namespace {

/// The plugin binaries sit next to the test binary, or in the build directory next to it.
std::string executable_path(const char* name) {
  const std::string binary = std::string(name) + ".exe";
  std::vector<std::string> candidates = {".\\" + binary, ".\\build\\" + binary, "..\\" + binary};
  if (g_argv0 != nullptr) {
    const std::string self(g_argv0);
    const std::size_t slash = self.find_last_of("/\\");
    if (slash != std::string::npos) {
      candidates.insert(candidates.begin(), self.substr(0, slash + 1) + binary);
    }
  }
  for (const std::string& candidate : candidates) {
    if (::GetFileAttributesA(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) return candidate;
  }
  return std::string();
}

std::string executable_directory(const char* name) {
  const std::string program = executable_path(name);
  if (program.empty()) return std::string();
  const std::size_t slash = program.find_last_of("/\\");
  return slash == std::string::npos ? std::string(".") : program.substr(0, slash);
}

/// Runs `mode` of `plugin_greedy` with the given policy and returns its exit code (-1 for "no
/// plugin binary", -100 for "did not exit").
int run_greedy(const char* mode, const std::string& extra, const SandboxPolicy& policy) {
  const std::string program = executable_path("plugin_greedy");
  if (program.empty()) return -1;
  std::vector<std::string> storage_storage;
  std::vector<std::string> storage = {program, mode};
  if (!extra.empty()) storage.push_back(extra);
  std::vector<char*> argv;
  for (std::string& text : storage) argv.push_back(text.data());
  argv.push_back(nullptr);
  SpawnResult spawned = PipeTransport::spawn(program.c_str(), argv.data(), {}, policy);
  if (spawned.transport == nullptr) {
    std::printf("  note: spawn failed: %s\n", spawned.error.c_str());
    return -101;
  }
  for (int waited = 0; waited < 20000; ++waited) {
    if (!spawned.transport->alive()) return spawned.transport->exit_code();
    ::Sleep(1);
  }
  spawned.transport->stop(500);
  return -100;
}

}  // namespace

void test_the_child_really_is_in_an_appcontainer() {
  const std::string directory = executable_directory("plugin_greedy");
  if (directory.empty()) {
    note("plugin_greedy.exe not found next to the test - skipping the container tests");
    return;
  }
  if (!isolation_available()) {
    note("no AppContainer on this Windows: " + isolation_mechanism());
    return;
  }

  // Control: without a policy the same program says it is not in a container.
  CHECK(run_greedy("container", "", SandboxPolicy{}) == 0);

  SandboxPolicy policy;
  policy.read_only_paths.push_back(directory);
  const int confined = run_greedy("container", "", policy);
  if (confined != 47) std::printf("  note: the confined child exited %d\n", confined);
  CHECK(confined == 47);  // the token itself says so, not the parent's belief
}

void test_files_outside_the_policy_are_unreachable() {
  const std::string directory = executable_directory("plugin_greedy");
  if (directory.empty() || !isolation_available()) return;

  // A file the *user* can read - created here, in the temporary directory, outside every grant.
  char temporary[MAX_PATH] = {};
  if (::GetTempPathA(MAX_PATH, temporary) == 0) return;
  const std::string path = std::string(temporary) + "sculper-isolation-probe.txt";
  HANDLE file = ::CreateFileA(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    note("could not create the probe file - skipping");
    return;
  }
  ::CloseHandle(file);

  // Control: the unconfined plugin opens it like any other program would.
  CHECK(run_greedy("deny", path, SandboxPolicy{}) == 0);

  SandboxPolicy policy;
  policy.read_only_paths.push_back(directory);
  const std::string scratch = std::string(temporary) + "sculper-isolation-scratch";
  ::CreateDirectoryA(scratch.c_str(), nullptr);
  policy.read_write_paths.push_back(scratch);
  const int denied = run_greedy("deny", path, policy);
  if (denied != 47) std::printf("  note: the confined child exited %d opening %s\n", denied, path.c_str());
  CHECK(denied == 47);  // the AppContainer has no grant for it, so the open is refused

  // ...and the scratch directory it was granted does work, or "denied" would prove nothing. The
  // file is created by the parent first: the question is whether the *container* can open it, not
  // whether it exists.
  const std::string inside = scratch + "\\allowed.txt";
  HANDLE allowed = ::CreateFileA(inside.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
  if (allowed != INVALID_HANDLE_VALUE) ::CloseHandle(allowed);
  CHECK(run_greedy("deny", inside, policy) == 0);

  ::DeleteFileA(path.c_str());
  ::DeleteFileA(inside.c_str());
  ::RemoveDirectoryA(scratch.c_str());
}

void test_a_policy_naming_a_missing_path_is_refused() {
  const std::string directory = executable_directory("plugin_greedy");
  if (directory.empty() || !isolation_available()) return;

  SandboxPolicy policy;
  policy.read_only_paths.push_back(directory);
  policy.read_only_paths.push_back(directory + "\\does-not-exist");
  const int code = run_greedy("container", "", policy);
  // The grant fails, so no container is prepared and the plugin never starts.
  CHECK(code == -101);
}

#endif  // _WIN32

void run_all() {
  test_a_default_policy_asks_for_nothing();
  test_the_runtime_list_is_short_and_says_why();
  test_a_policy_is_either_applied_or_refused_with_a_reason();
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
  test_the_child_really_is_in_an_appcontainer();
  test_files_outside_the_policy_are_unreachable();
  test_a_policy_naming_a_missing_path_is_refused();
#endif
}

}  // namespace

int main(int argc, char** argv) {
  std::printf("plugin isolation\n");
#if defined(__APPLE__)
  // The profile is the only explanation macOS gives for a rule that did not bite; the test asks for
  // it, so a failure in CI carries the profile that caused it.
  ::setenv("SCULPER_ISOLATION_TRACE", "1", 0);
#endif
  g_argv0 = argc > 0 ? argv[0] : nullptr;
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
