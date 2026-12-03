// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The second sandbox: what a plugin may *reach*.
//
// `sandbox.h` limits what a plugin may cost; a plugin that costs nothing can still read the user's
// SSH keys and post them somewhere. This file is the other half - which files it may open, and
// whether it may open a socket at all - and it is written to be readable as a list of decisions,
// because a sandbox nobody can read is a sandbox nobody can audit.
//
// Four decisions:
//
//  * **An allowlist, never a denylist.** A policy names the directories a plugin may read and the
//    one it may write; everything else is denied by the kernel, including files that do not exist
//    yet. A list of forbidden paths is a list that is wrong the day a new one appears.
//
//  * **Applied in the child, between fork and exec.** The policy belongs to the plugin process and
//    survives `execve`; a plugin cannot relax it, because the mechanisms used here (Landlock,
//    seccomp) can only ever be tightened. If the policy asks for something the platform cannot
//    give, the plugin does not start - a host that believes in an isolation it does not have is
//    worse off than one that refuses to run plugins.
//
//  * **The runtime has to be in the list, and that is not a loophole.** The dynamic loader needs
//    `/lib`, `/usr/lib` and `ld.so.cache` *after* the policy is in force, so `default_plugin_policy`
//    names them explicitly. They are readable either way, but they are in the list rather than
//    forgotten, and a test proves a real, dynamically linked plugin still starts under it.
//
//  * **What each platform actually does is reported, not implied.** Linux: Landlock for files
//    (kernel 5.13+, ABI queried at run time) and a seccomp filter that refuses `socket`,
//    `socketpair`, `connect`, `bind`, `listen` and `accept`. macOS: `sandbox_init` with an SBPL
//    profile (`deny default`, the policy's paths, `deny network*`) - deprecated since 10.8 and still
//    the only self-confinement an unprivileged process has; the App Sandbox is the supported route
//    for a signed bundle, which a development build is not. Windows: an AppContainer prepared by the
//    parent and attached at creation (`isolation_prepare_container`), with the policy's paths granted
//    as ACLs and no capabilities - so no sockets. `isolation_mechanism` is the string the host logs,
//    so a bug report says which one was in force.

#pragma once

#include <string>
#include <vector>

namespace sculper::plugins {

/// What a plugin may reach. Empty path lists mean "nothing outside the runtime", which is a policy
/// worth having: a plugin with no directories can compute over what it is given and nothing else.
struct SandboxPolicy {
  /// Directories (or files) it may read and execute.
  std::vector<std::string> read_only_paths;
  /// Directories it may write, create and remove in.
  std::vector<std::string> read_write_paths;
  /// Whether sockets are refused. Off in a default-constructed policy on purpose: that policy has to
  /// mean "I asked for nothing", or every existing spawn path would suddenly be confined by happenstance.
  /// `default_plugin_policy` turns it on, and so does any host that wants a plugin.
  bool deny_network = false;
  /// Whether a policy that cannot be enforced stops the plugin. True is the safe default: the host
  /// is told "not isolated" by a plugin that does not start, not by one that starts anyway.
  bool require = true;

  /// Whether this policy asks for anything at all. A default-constructed policy asks for nothing,
  /// which is what the existing spawn paths get - so nothing changes for a caller that does not opt
  /// in, and the opt-in is one line.
  bool asks_for_anything() const {
    return !read_only_paths.empty() || !read_write_paths.empty() || deny_network;
  }
};

/// The policy a plugin gets: its own install directory read-only, one scratch directory
/// read-write, the loader's runtime read-only, and no sockets. Only the paths that exist on this
/// machine are added, so the same call works on a distribution that spells `/lib64` differently.
SandboxPolicy default_plugin_policy(const std::string& plugin_directory,
                                    const std::string& scratch_directory);

/// The directories a dynamically linked program needs *after* a policy is in force. Exposed for the
/// tests, which assert that the list is complete by starting a real plugin under it.
std::vector<std::string> runtime_paths();

/// What was actually put in force. `ok` means "everything the policy asked for is true".
struct IsolationReport {
  bool ok = false;         ///< every requested part is in force
  bool files = false;      ///< file access is restricted to the allowlist
  bool network = false;    ///< sockets are refused
  std::string mechanism;   ///< "landlock abi 6 + seccomp", "none on this platform", ...
  std::string error;       ///< empty when ok; the reason otherwise, naming the missing part
};

/// Whether this build and this kernel can isolate at all. False on macOS and Windows in this
/// version - see the header comment - and false on a Linux kernel older than 5.13.
bool isolation_available();

/// One line for the log and for tests: the mechanism, or why there is none.
std::string isolation_mechanism();

/// Puts `policy` in force for the *current* process (in the child, after the rlimits and before
/// exec). Returns `report.ok`; on failure `report.error` says which part could not be applied, and
/// the caller must not start the plugin.
///
/// On Windows there is nothing this function can do: a process cannot *enter* an AppContainer, so the
/// transport attaches one at creation time (`isolation_prepare_container` below) and this refuses with
/// that sentence. Callers that spawn should use the transport hook, not this one.
bool apply_isolation(const SandboxPolicy& policy, IsolationReport* report);

#if defined(__APPLE__)
/// The SBPL profile a policy turns into. Exposed because a sandbox rule that does not bite has no
/// error message - the only way to find out is to look at what was actually applied.
std::string isolation_profile(const SandboxPolicy& policy);
#endif

#if defined(_WIN32)
// The AppContainer, prepared by the parent. Opaque `void*` keeps <windows.h> out of this header, the
// same way `sandbox.h` keeps it out of the job object's declarations.

/// Registers (once) the plugin's AppContainer profile and grants it exactly `policy`'s paths: read
/// and execute for `read_only_paths`, everything for `read_write_paths`, traverse on their ancestors.
/// Null on failure, with `error` naming the call.
void* isolation_prepare_container(const SandboxPolicy& policy, std::string* error);

/// Adds the container's security capabilities to a `PROC_THREAD_ATTRIBUTE` list, so the next
/// `CreateProcessW` starts the plugin inside it. The container must outlive that call.
bool isolation_attach_container(void* container, void* attribute_list, std::string* error);

/// Frees the SID and the capability block. The registered profile stays: deleting it while a plugin
/// still runs is a race, and registering one per start is a registry write per start.
void isolation_release_container(void* container);
#endif

}  // namespace sculper::plugins
