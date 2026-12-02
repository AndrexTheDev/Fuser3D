// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The sandbox: what a plugin is allowed to cost.
//
// The watchdog notices a plugin that has stopped talking and starts it again. It does not stop a
// plugin from eating the machine while it is still talking, and that is the difference between
// "supervised" and "sandboxed". This file is the second half: limits that the *kernel* enforces, so
// that a plugin which allocates without end, writes a terabyte, or spins forever dies alone.
//
// Four decisions:
//
//  * **The limits are set between fork and exec.** They belong to the child and to nothing else: a
//    limit set in the host would follow the host for the rest of its life, and a plugin's budget is
//    not the editor's budget. If a limit cannot be set, the child refuses to exec at all - a plugin
//    that starts without its limits is worse than one that does not start.
//
//  * **Zero means unlimited, and that is the default.** A plugin that needs more than a guess is a
//    plugin whose manifest says so; a limit that silently breaks working plugins is a bug report, not
//    a security feature. `default_plugin_limits()` is the one everybody actually gets: no address
//    space limit (the sanitizers and real renderers need terabytes of *virtual* space), 64 MiB of
//    files, 256 open files.
//
//  * **What this is not.** These are resource limits, not a jail: a plugin can still read every file
//    the user can read, open a socket, and talk to the network. File-system isolation (a mount or
//    container namespace), network denial and a Windows job object with the same numbers are the
//    next piece, and they are named as open in the roadmap rather than implied by this file's name.
//
//  * **Every limit is reported, not just enforced.** `apply_sandbox` returns which limit failed and
//    why, so a plugin that cannot start says "RLIMIT_AS" instead of "exit code 127".

#pragma once

#include <cstdint>
#include <string>

namespace sculper::plugins {

/// What a plugin may cost. Zero means "no limit" for that resource.
struct SandboxLimits {
  std::uint64_t address_space_bytes = 0;  ///< RLIMIT_AS: virtual memory, 8 MiB .. 64 GiB
  std::uint32_t cpu_seconds = 0;          ///< RLIMIT_CPU: total CPU time, 1 .. 3600
  std::uint64_t file_bytes = 0;           ///< RLIMIT_FSIZE: the largest file it may write
  std::uint32_t open_files = 0;           ///< RLIMIT_NOFILE: descriptors, 8 .. 65536

  /// Clamps every non-zero field into a range that leaves a process able to run at all. A 1 KiB
  /// address space would make the child fail in `exec`, which reads as "the plugin is broken".
  SandboxLimits sane() const;
  /// Whether anything at all is limited.
  bool limits_anything() const;
};

/// The limits a plugin gets when nobody says otherwise: no address-space limit, 64 MiB of files, 256
/// descriptors. Deliberately not a CPU limit - a plugin that legitimately bakes a mesh for a minute
/// must not be killed for it.
SandboxLimits default_plugin_limits();

/// Whether this build can limit a child at all. False on Windows, where the same numbers belong in a
/// job object, which is not written yet.
bool sandbox_supported();

/// Applies `limits` to the *current* process (to be called in the child, after fork and before exec).
/// Returns true when every requested limit was set; on failure `error` says which one, and the caller
/// must not exec.
bool apply_sandbox(const SandboxLimits& limits, std::string* error);

/// The name of the resource behind each field, for error messages and tests. Never null.
const char* sandbox_limit_name(int index);

}  // namespace sculper::plugins
