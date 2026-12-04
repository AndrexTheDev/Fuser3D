// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The file-system and network half of the plugin sandbox.
//
// Linux has two mechanisms that need no root, no container and no helper binary, and both can only
// be tightened once set:
//
//  * **Landlock** (kernel 5.13+) answers "which paths may this process open", as a set of rules
//    attached to the process. The ABI is queried at run time, because a distribution kernel may be
//    older than the headers this file was compiled against, and a rule naming an access right the
//    kernel does not know is refused with EINVAL - a failure that would look like "the plugin is
//    broken".
//
//  * **A seccomp filter** answers "may this process create a socket". Landlock ABI 4 can also
//    restrict TCP connect/bind, but a plugin has no business opening any socket: the protocol runs
//    over two inherited pipes, so the whole class is refused and the ABI question disappears.
//
// Both are installed in the child, after the rlimits and before `execve`, and both survive the exec.
// If either cannot be installed the plugin does not start - `apply_isolation` says which one, and
// `SpawnResult::isolation` carries it to the host.
//
// macOS and Windows are refused *with a sentence* instead of a silent no-op: on macOS an
// unprivileged process cannot confine itself (the App Sandbox needs entitlements and a signed
// bundle), and on Windows the mechanism would be an AppContainer token, which is not implemented
// here; a job object limits cost, not access. Those two sentences are the honest state of M7, and
// they are in `isolation_mechanism()` where the host's log will find them.

#include "isolation.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#if defined(__linux__)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#include <fcntl.h>
#include <limits.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#elif !defined(_WIN32)
#include <cstdio>
#include <cstdlib>

// The portable half needs `stat` for its "only paths that exist" filter - and on macOS that header is
// not pulled in by anything above, which is how this file first failed to build there.
#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace sculper::plugins {

std::vector<std::string> runtime_paths() {
  // The loader, the C++ runtime and the three device files a process may legitimately touch. Kept
  // here rather than derived from `ldd`, because a plugin may be a static binary and because a list
  // that changes with the host's own linkage is not a policy. Windows needs none of them: the PE
  // loader lives in ntdll, and a plugin's own DLLs sit next to it (which is the plugin directory).
#if defined(_WIN32)
  return {};
#elif defined(__APPLE__)
  // macOS has no `ld.so.cache`: the dynamic loader reads a shared cache under `/System`, and the
  // cryptex path is where a recent macOS actually keeps the libraries that used to live in `/usr/lib`.
  // The two spellings of the system libraries are not the same path, and on a recent macOS neither
  // is a symlink: the loader's own copy of libc++ lives under the *cryptex* mount, which is a volume
  // of its own and not a subtree of `/System/Library`. Listing only the old spelling is a profile in
  // which the dynamic loader cannot read a library it must have - and dyld's answer to that is
  // `abort_with_payload`, i.e. the child dies with SIGABRT before it can say a word. Order is
  // irrelevant; paths that do not exist are dropped by the caller.
  return {
      "/usr/lib",
      "/System/Library",
      "/System/Volumes/Preboot/Cryptexes/OS",
      "/System/Cryptexes",
      "/Library/Apple",
      "/usr/share",
      "/dev/null",
      "/dev/zero",
      "/dev/urandom",
  };
#else
  return {
      "/lib",         "/lib64",     "/usr/lib",      "/usr/lib64", "/etc/ld.so.cache",
      "/dev/null",    "/dev/zero",  "/dev/urandom",
  };
#endif
}

#if !defined(_WIN32)

namespace {

bool path_exists(const std::string& path) {
  struct stat info {};
  return ::stat(path.c_str(), &info) == 0;
}

}  // namespace

#endif  // !defined(_WIN32)

SandboxPolicy default_plugin_policy(const std::string& plugin_directory,
                                    const std::string& scratch_directory) {
  SandboxPolicy policy;
#if defined(_WIN32)
  if (!plugin_directory.empty()) policy.read_only_paths.push_back(plugin_directory);
#else
  // Only the paths that exist: the same call has to work on a distribution that spells `/lib64`
  // differently, and a rule naming a path that is not there is a refused start.
  for (const std::string& path : runtime_paths()) {
    if (path_exists(path)) policy.read_only_paths.push_back(path);
  }
  if (!plugin_directory.empty() && path_exists(plugin_directory)) {
    policy.read_only_paths.push_back(plugin_directory);
  }
#endif
  if (!scratch_directory.empty()) policy.read_write_paths.push_back(scratch_directory);
  policy.deny_network = true;
  policy.require = true;
  return policy;
}

#if defined(_WIN32)

// Filled in by `isolation_win.cc`, which is the file the Windows builds compile.

#elif defined(__linux__)

namespace {

// Landlock's own constants, spelled out instead of included: `linux/landlock.h` only exists on
// headers new enough to know the call, and this file has to compile on older ones to *report* that
// the kernel is too old. The syscall numbers are the same on x86-64 and AArch64 (444..446), which is
// why they are defined rather than looked up per architecture.
constexpr long kSysLandlockCreateRuleset = 444;
constexpr long kSysLandlockAddRule = 445;
constexpr long kSysLandlockRestrictSelf = 446;
constexpr long kCreateRulesetVersion = 1;
constexpr long kRulePathBeneath = 1;

constexpr std::uint64_t kExecute = 1ull << 0;
constexpr std::uint64_t kWriteFile = 1ull << 1;
constexpr std::uint64_t kReadFile = 1ull << 2;
constexpr std::uint64_t kReadDir = 1ull << 3;
constexpr std::uint64_t kRemoveDir = 1ull << 4;
constexpr std::uint64_t kRemoveFile = 1ull << 5;
constexpr std::uint64_t kMakeChar = 1ull << 6;
constexpr std::uint64_t kMakeDir = 1ull << 7;
constexpr std::uint64_t kMakeReg = 1ull << 8;
constexpr std::uint64_t kMakeSock = 1ull << 9;
constexpr std::uint64_t kMakeFifo = 1ull << 10;
constexpr std::uint64_t kMakeBlock = 1ull << 11;
constexpr std::uint64_t kMakeSym = 1ull << 12;
constexpr std::uint64_t kRefer = 1ull << 13;    // ABI 2
constexpr std::uint64_t kTruncate = 1ull << 14;  // ABI 3

struct LandlockRulesetAttr {
  std::uint64_t handled_access_fs;
  std::uint64_t handled_access_net;
};

struct LandlockPathBeneathAttr {
  std::uint64_t allowed_access;
  std::int32_t parent_fd;
} __attribute__((packed));

// seccomp's BPF, likewise written out: five structs and six constants, against a header that is
// present everywhere but whose `SECCOMP_RET_*` spellings have moved between kernel versions.
struct LocalSockFilter {
  std::uint16_t code;
  std::uint8_t jt;
  std::uint8_t jf;
  std::uint32_t k;
};

struct LocalSockFprog {
  std::uint16_t len;
  LocalSockFilter* filter;
};

struct LocalSeccompData {
  std::int32_t nr;
  std::uint32_t arch;
  std::uint64_t instruction_pointer;
  std::uint64_t args[6];
};

constexpr std::uint16_t kLdWriteAbs = 0x20;
constexpr std::uint16_t kJmpEqK = 0x15;
constexpr std::uint16_t kRetK = 0x06;
constexpr std::uint32_t kRetAllow = 0x7fff0000u;
constexpr std::uint32_t kRetErrno = 0x00050000u;
constexpr int kSeccompModeFilter = 2;

#if defined(__x86_64__)
constexpr std::uint32_t kAuditArch = 0xC000003Eu;
#elif defined(__aarch64__)
constexpr std::uint32_t kAuditArch = 0xC00000B7u;
#else
constexpr std::uint32_t kAuditArch = 0;
#endif

int landlock_abi() {
  const long abi = ::syscall(kSysLandlockCreateRuleset, nullptr, static_cast<std::size_t>(0),
                             kCreateRulesetVersion);
  if (abi <= 0) return 0;
  return static_cast<int>(abi);
}

std::uint64_t handled_access(int abi) {
  std::uint64_t handled = kExecute | kWriteFile | kReadFile | kReadDir | kRemoveDir | kRemoveFile |
                          kMakeChar | kMakeDir | kMakeReg | kMakeSock | kMakeFifo | kMakeBlock |
                          kMakeSym;
  if (abi >= 2) handled |= kRefer;
  if (abi >= 3) handled |= kTruncate;
  return handled;
}

/// The rights a rule grants for `path`, which depends on whether it is a directory: a file gets read,
/// write and truncate and nothing else, because "create a file in /dev/null" is not a thing.
std::uint64_t access_for(const std::string& path, bool writable, std::uint64_t handled) {
  struct stat info {};
  if (::stat(path.c_str(), &info) != 0) return 0;
  if (S_ISDIR(info.st_mode)) {
    return writable ? handled : (kExecute | kReadFile | kReadDir);
  }
  const std::uint64_t file_access = kReadFile | kWriteFile | (handled & kTruncate);
  return writable ? (file_access | kExecute) : kReadFile;
}

bool add_path_rule(int ruleset, const std::string& path, std::uint64_t access, std::string* error) {
  if (access == 0) {
    if (error != nullptr) *error = path + ": no such path";
    return false;
  }
  const int fd = ::open(path.c_str(), O_PATH | O_CLOEXEC);
  if (fd < 0) {
    if (error != nullptr) *error = path + ": " + std::strerror(errno);
    return false;
  }
  LandlockPathBeneathAttr attr{};
  attr.allowed_access = access;
  attr.parent_fd = static_cast<std::int32_t>(fd);
  const long rc = ::syscall(kSysLandlockAddRule, ruleset, kRulePathBeneath, &attr,
                            static_cast<std::size_t>(0));
  const int saved = errno;
  ::close(fd);
  if (rc != 0) {
    if (error != nullptr) *error = path + ": landlock_add_rule: " + std::strerror(saved);
    return false;
  }
  return true;
}

bool apply_landlock(const SandboxPolicy& policy, int abi, std::string* error) {
  const std::uint64_t handled = handled_access(abi);
  LandlockRulesetAttr attr{};
  attr.handled_access_fs = handled;
  attr.handled_access_net = 0;
  // ABI 1 knows only the first field; passing the larger struct there is EINVAL, which reads as
  // "landlock is broken" instead of "the kernel is old".
  const std::size_t size = abi >= 4 ? sizeof(LandlockRulesetAttr) : sizeof(std::uint64_t);
  const long created = ::syscall(kSysLandlockCreateRuleset, &attr, size, static_cast<std::size_t>(0));
  if (created < 0) {
    if (error != nullptr) {
      *error = std::string("landlock_create_ruleset: ") + std::strerror(errno);
    }
    return false;
  }
  const int ruleset = static_cast<int>(created);
  bool ok = true;
  for (const std::string& path : policy.read_only_paths) {
    if (!ok) break;
    ok = add_path_rule(ruleset, path, access_for(path, false, handled), error);
  }
  for (const std::string& path : policy.read_write_paths) {
    if (!ok) break;
    ok = add_path_rule(ruleset, path, access_for(path, true, handled), error);
  }
  if (ok && ::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
    if (error != nullptr) *error = std::string("PR_SET_NO_NEW_PRIVS: ") + std::strerror(errno);
    ok = false;
  }
  if (ok) {
    const long restricted = ::syscall(kSysLandlockRestrictSelf, ruleset, static_cast<std::size_t>(0));
    if (restricted != 0) {
      if (error != nullptr) {
        *error = std::string("landlock_restrict_self: ") + std::strerror(errno);
      }
      ok = false;
    }
  }
  ::close(ruleset);
  return ok;
}

bool apply_seccomp(std::string* error) {
  if (kAuditArch == 0) {
    if (error != nullptr) *error = "seccomp: this architecture is not known to the filter";
    return false;
  }
#if defined(SYS_socket) && defined(SYS_socketpair) && defined(SYS_connect) && defined(SYS_bind) && \
    defined(SYS_listen) && defined(SYS_accept)
  const std::uint32_t refused[] = {
      static_cast<std::uint32_t>(SYS_socket),   static_cast<std::uint32_t>(SYS_socketpair),
      static_cast<std::uint32_t>(SYS_connect),  static_cast<std::uint32_t>(SYS_bind),
      static_cast<std::uint32_t>(SYS_listen),   static_cast<std::uint32_t>(SYS_accept),
  };
  std::vector<LocalSockFilter> filter;
  filter.reserve(4 + 2 * (sizeof(refused) / sizeof(refused[0])));
  // The architecture is checked first: a filter written for one ABI must not be applied to another,
  // and returning "allow" for an unknown one is the only answer that does not tear the process.
  filter.push_back({kLdWriteAbs, 0, 0, static_cast<std::uint32_t>(offsetof(LocalSeccompData, arch))});
  filter.push_back({kJmpEqK, 1, 0, kAuditArch});
  filter.push_back({kRetK, 0, 0, kRetAllow});
  filter.push_back({kLdWriteAbs, 0, 0, static_cast<std::uint32_t>(offsetof(LocalSeccompData, nr))});
  for (const std::uint32_t number : refused) {
    filter.push_back({kJmpEqK, 0, 1, number});
    filter.push_back({kRetK, 0, 0, kRetErrno | static_cast<std::uint32_t>(EACCES)});
  }
  filter.push_back({kRetK, 0, 0, kRetAllow});

  LocalSockFprog program{};
  program.len = static_cast<std::uint16_t>(filter.size());
  program.filter = filter.data();
  if (::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
    if (error != nullptr) *error = std::string("PR_SET_NO_NEW_PRIVS: ") + std::strerror(errno);
    return false;
  }
  if (::prctl(PR_SET_SECCOMP, kSeccompModeFilter, &program, 0, 0) != 0) {
    if (error != nullptr) *error = std::string("PR_SET_SECCOMP: ") + std::strerror(errno);
    return false;
  }
  return true;
#else
  if (error != nullptr) *error = "seccomp: this platform has no socket syscall numbers";
  return false;
#endif
}

}  // namespace

bool isolation_available() { return landlock_abi() > 0; }

std::string isolation_mechanism() {
  const int abi = landlock_abi();
  if (abi == 0) return "none (no Landlock on this kernel)";
  return "landlock abi " + std::to_string(abi) + " + seccomp";
}

bool apply_isolation(const SandboxPolicy& policy, IsolationReport* report) {
  IsolationReport local;
  IsolationReport& out = report != nullptr ? *report : local;
  out = IsolationReport{};
  out.mechanism = isolation_mechanism();

  if (!policy.asks_for_anything()) {
    // Nothing to confine. Reported as such rather than as "isolated".
    out.ok = true;
    return true;
  }

  const bool wants_files = !policy.read_only_paths.empty() || !policy.read_write_paths.empty();
  if (wants_files) {
    const int abi = landlock_abi();
    if (abi == 0) {
      out.error = "file-system isolation needs Landlock (Linux 5.13+); this kernel has none";
      return false;
    }
    std::string error;
    if (!apply_landlock(policy, abi, &error)) {
      out.error = "files: " + error;
      return false;
    }
    out.files = true;
  }
  // Written as a separate step and not as `&&`: a plugin whose files are confined but whose sockets
  // are open is not "half isolated", it is not isolated, and the report has to survive the denial.
  if (policy.deny_network) {
    std::string error;
    if (!apply_seccomp(&error)) {
      out.error = "network: " + error;
      return false;
    }
    out.network = true;
  }
  out.ok = true;
  return true;
}

#elif defined(__APPLE__)

// macOS: `sandbox_init` with an SBPL profile. Deprecated since 10.8 and still the only way an
// unprivileged process can confine itself; the App Sandbox is the supported route for a *signed
// bundle*, and Sculper's plugins are child processes of an unsigned development build, so this is
// what is available - and it is real: the kernel enforces the profile, and it is inherited by
// everything the plugin starts.
//
// The profile is written the same way the Linux allowlist is: `deny default`, then allow exactly the
// policy's paths (read for the plugin and the runtime, write for the scratch directory) and deny the
// network unless the policy allows it.

extern "C" int sandbox_init(const char* profile, std::uint64_t flags, char** error);
extern "C" void sandbox_free_error(char* error);

namespace {

/// One path in SBPL: quoted, so that a quote or a backslash in a path cannot end the string and
/// inject a rule.
std::string sbpl_quote(const std::string& path) {
  std::string escaped;
  escaped.reserve(path.size() + 2);
  for (const char character : path) {
    if (character == '"' || character == '\\') escaped.push_back('\\');
    escaped.push_back(character);
  }
  return escaped;
}

/// `path` with every symlink resolved, the way the kernel sees the vnode.
std::string sbpl_resolved(const std::string& path) {
  char buffer[PATH_MAX] = {};
  if (::realpath(path.c_str(), buffer) != nullptr) return buffer;
  return path;
}

/// Every directory on the way to `path`. macOS asks for `file-read-metadata` on each of them before it
/// will resolve the last one - the same walk Windows calls `FILE_TRAVERSE`.
std::vector<std::string> sbpl_ancestors(const std::string& path) {
  std::vector<std::string> parents;
  std::string current = path;
  for (;;) {
    const std::size_t slash = current.find_last_of('/');
    if (slash == std::string::npos || slash == 0) break;
    current = current.substr(0, slash);
    parents.push_back(current);
  }
  return parents;
}

/// Frees a path in one spelling; the kernel checks two.
///
/// The file operations are checked against the resolved vnode path, but the *lookups* on the way there
/// are checked against the path the process wrote. `/tmp/sculper-x` therefore needs rules for
/// `/private/tmp/sculper-x` (the vnode) and for `/tmp`, `/tmp/sculper-x` (the walk). A profile with only
/// the resolved spelling denies the read the policy promised - which is exactly what a CI run showed.
void sbpl_append(std::string& profile, const std::string& rule) {
  if (profile.find(rule) == std::string::npos) profile += rule;
}

void sbpl_add_path(std::string& profile, const std::string& path, bool writable) {
  std::vector<std::string> spellings {sbpl_resolved(path)};
  if (spellings.front() != path) spellings.push_back(path);
  for (const std::string& spelling : spellings) {
    sbpl_append(profile, "(allow file-read* (subpath \"" + sbpl_quote(spelling) + "\"))\n");
    // A library the process may *read* is not yet a library it may *execute*: mapping code pages is
    // its own operation in the Seatbelt policy language. A profile that allows `file-read*` and not
    // this starts a plugin that dies in the dynamic loader - and it dies as a process, so the only
    // thing the host sees is "started, then gone", which is exactly the sentence the session test
    // made visible. Allowing it for the same paths the policy already grants read access to does not
    // widen the policy by one path.
    sbpl_append(profile, "(allow file-map-executable (subpath \"" + sbpl_quote(spelling) + "\"))\n");
    if (writable) {
      sbpl_append(profile, "(allow file-write* (subpath \"" + sbpl_quote(spelling) + "\"))\n");
    }
    for (const std::string& parent : sbpl_ancestors(spelling)) {
      sbpl_append(profile, "(allow file-read-metadata (literal \"" + sbpl_quote(parent) + "\"))\n");
    }
  }
}

std::string build_profile(const SandboxPolicy& policy) {
  std::string profile = "(version 1)\n(deny default)\n";
  // Fork and exec stay allowed on purpose: the Linux side allows them too, and a plugin that starts
  // a helper is a cost question (`sandbox.h`), not an access question.
  profile += "(allow process*)\n";
  // Reading kernel state and talking to the window server are not file access; a plugin that cannot
  // ask `sysctl` for the CPU count is a plugin with a bug report, not with a hole.
  profile += "(allow sysctl-read)\n(allow mach-lookup)\n";
  for (const std::string& path : policy.read_only_paths) sbpl_add_path(profile, path, false);
  for (const std::string& path : policy.read_write_paths) sbpl_add_path(profile, path, true);
  // The default is deny, so this line is explicit for the reader and harmless for the kernel - and
  // its absence is what lets a policy that allows the network actually use it.
  profile += policy.deny_network ? "(deny network*)\n" : "(allow network*)\n";
  return profile;
}

}  // namespace

bool isolation_available() { return true; }

std::string isolation_mechanism() {
  return "sandbox_init SBPL profile (deny default, policy paths, network denied unless allowed)";
}

std::string isolation_profile(const SandboxPolicy& policy) { return build_profile(policy); }

bool apply_isolation(const SandboxPolicy& policy, IsolationReport* report) {
  IsolationReport local;
  IsolationReport& out = report != nullptr ? *report : local;
  out = IsolationReport{};
  out.mechanism = isolation_mechanism();
  if (!policy.asks_for_anything()) {
    out.ok = true;
    return true;
  }
  const bool wants_files = !policy.read_only_paths.empty() || !policy.read_write_paths.empty();
  // A rule naming a path that is not there is not an error for SBPL - it matches nothing, and the
  // plugin would run with less access than the policy promised. Refused here, like on Linux.
  for (const std::vector<std::string>* paths : {&policy.read_only_paths, &policy.read_write_paths}) {
    for (const std::string& path : *paths) {
      struct stat info {};
      if (::stat(path.c_str(), &info) != 0) {
        out.error = path + ": no such path";
        return false;
      }
    }
  }
  const std::string profile = build_profile(policy);
  // A trace switch, not a log line: the profile is the only way to find out why a rule did not bite,
  // and CI is the only place where macOS can be asked. `SCULPER_ISOLATION_TRACE=1` prints it.
  if (::getenv("SCULPER_ISOLATION_TRACE") != nullptr) {
    ::fprintf(stderr, "sculper isolation profile:\n%s\n", profile.c_str());
  }
  char* error = nullptr;
  const int result = sandbox_init(profile.c_str(), 0, &error);
  if (::getenv("SCULPER_ISOLATION_TRACE") != nullptr) {
    ::fprintf(stderr, "sculper sandbox_init -> %d (%s)\n", result, error != nullptr ? error : "no error");
  }
  if (result != 0) {
    out.error = error != nullptr ? std::string("sandbox_init: ") + error : "sandbox_init refused the profile";
    if (error != nullptr) sandbox_free_error(error);
    return false;
  }
  if (error != nullptr) sandbox_free_error(error);
  out.files = wants_files;
  out.network = policy.deny_network;
  out.ok = true;
  return true;
}

#else  // neither Linux nor macOS

bool isolation_available() { return false; }

std::string isolation_mechanism() {
  return "none (no unprivileged self-confinement on this platform)";
}

bool apply_isolation(const SandboxPolicy& policy, IsolationReport* report) {
  IsolationReport local;
  IsolationReport& out = report != nullptr ? *report : local;
  out = IsolationReport{};
  out.mechanism = isolation_mechanism();
  if (!policy.asks_for_anything()) {
    out.ok = true;
    return true;
  }
  out.error = "isolation is not available on this platform: " + out.mechanism;
  return false;
}

#endif  // Linux / macOS

}  // namespace sculper::plugins
