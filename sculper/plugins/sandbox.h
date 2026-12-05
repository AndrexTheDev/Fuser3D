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
//  * **Two mechanisms, one set of numbers.** On POSIX the numbers are rlimits, set inside the child.
//    On Windows they are a job object, and the mapping is close rather than exact: committed memory
//    instead of address space, user-mode time instead of `RLIMIT_CPU`, and **no equivalent at all**
//    for a file-size or handle-count limit. `sandbox_can_express` answers which of the requested
//    numbers this platform can actually enforce, so a caller that is told `limits_applied` is not
//    being told a half-truth.
//
//  * **What this is not - and what the other half is.** These are resource limits, not a jail: a
//    plugin that costs nothing can still read the user's files. That question is answered by
//    `isolation.h`, which comes *after* this one in the child and confines what a plugin may reach
//    (Landlock plus a seccomp filter on Linux, and a refusal that says why on the platforms where
//    nothing unprivileged exists). The two files are one sandbox in two halves: cost here, access
//    there, and neither claims the other's work.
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

/// Whether this build can limit a child at all. True on POSIX (rlimits) and on Windows (a job
/// object); it stays a question because a sandboxed or WASI build has no processes.
bool sandbox_supported();

/// Whether this platform can enforce every limit the caller asked for. True on POSIX - all four are
/// rlimits. On Windows the two that are about files have no equivalent, so a request that names one
/// answers false, and `SpawnResult::limits_applied` carries that answer to the caller.
bool sandbox_can_express(const SandboxLimits& limits);

/// Applies `limits` to the *current* process (to be called in the child, after fork and before exec).
/// Returns true when every requested limit was set; on failure `error` says which one, and the caller
/// must not exec.
bool apply_sandbox(const SandboxLimits& limits, std::string* error);

/// The name of the resource behind each field, for error messages and tests. Never null.
const char* sandbox_limit_name(int index);

#if defined(_WIN32)
// The job object. Only the Windows transport calls these, and that is the point: the limits belong to
// the process, and the transport is what has a process. `void*` keeps <windows.h> out of this header.

/// A job carrying `limits`, to be handed to a process that has not started yet, or null (`error`
/// names the call that failed). The job also refuses more than one process (a plugin is one process:
/// a helper it starts would otherwise inherit nothing but freedom) and dies with the host's handle.
void* sandbox_create_job(const SandboxLimits& limits, std::string* error);

/// Puts a *suspended* process into the job. The transport creates the process with
/// `CREATE_SUSPENDED` and resumes it only after this succeeded, so there is no window in which the
/// plugin runs before it is in its box.
bool sandbox_assign_job(void* job, void* process, std::string* error);

/// Closes the handle. With `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE` this also ends a plugin that is still
/// running - which is what stop() wants, and why this is called last.
void sandbox_close_job(void* job);
#endif

}  // namespace sculper::plugins
