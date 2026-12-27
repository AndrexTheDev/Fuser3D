// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The process boundary: a plugin is a child process on the other end of two pipes.
//
// The second half of M7's plugin host. The first half - frames, the capability check, the call table
// - is arithmetic over bytes and is tested against two arrays. This half is the operating system, so
// it is tested against a real child process and a real pipe: fork, exec, read, write, waitpid on
// POSIX, CreateProcessW and anonymous pipes on Windows. The two implementations share everything
// above this file and nothing below it, which is why they live in two files: `pipe.cc` keeps the
// portable link (`PipePlugin`) plus the POSIX transport, `named_pipe.cc` the Windows one.
//
// Three decisions worth the words:
//
//  * **The host ignores SIGPIPE.** A plugin that dies mid-call closes its stdin, and a plain write()
//    into that pipe would kill the editor with a signal it did not ask for. The signal is set to
//    ignored when a child is started, and a failed write is reported as what it is: the plugin is
//    gone.
//
//  * **Reading never blocks.** The read end is non-blocking: `receive` returns what is there, 0 when
//    there is nothing, and the host decides how much work a frame may cost via its byte budget. A
//    blocking read with a timeout would need a clock the host does not have.
//
//  * **Closing stdin is the polite stop.** A plugin that reads its protocol from stdin sees EOF and
//    can shut down cleanly; only a plugin that ignores that gets a signal, and only after a grace
//    period. The grace period is why a watchdog is still on the list - this is a stop, not a
//    guarantee. On Windows the ladder has one rung fewer: there is no SIGTERM for a process without
//    a console, so the step after the grace period is TerminateProcess. Spelled out because "stop"
//    meaning three different things on three platforms is how a shutdown bug survives review.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "host.h"
#include "isolation.h"
#include "sandbox.h"
#include "supervisor.h"

namespace sculper::plugins {

/// Whether this build can start a child process at all. True on POSIX and on Windows; it stays a
/// question rather than a constant because the caller has to ask before it offers plugins to the
/// user, and because there is still a platform on which the answer is "no" (a WASM or sandboxed
/// build has no processes), and "the menu entry is there but nothing happens" is worse than no entry.
bool pipe_transport_supported();

class PipeTransport;

struct SpawnResult {
  std::unique_ptr<PipeTransport> transport;  ///< null when the spawn failed
  std::string error;                         ///< empty on success; the OS's own words otherwise
  /// Whether the `limits` the caller asked for are in force. True when nothing was asked for. False
  /// on Windows, where the equivalent is a job object that is not written yet - reported instead of
  /// silently ignored, because a supervisor that believes in limits it does not have is worse off
  /// than one that knows it has none.
  bool limits_applied = false;
  /// What was put in force about files and sockets. `ok` true and `mechanism` empty means the caller
  /// asked for nothing; `ok` false means the policy could not be enforced and - unless the policy
  /// said otherwise - the plugin was never started.
  IsolationReport isolation;
};

/// A plugin process with the protocol on its stdin and stdout. Its stderr is inherited, so its
/// diagnostics end up in the host's log instead of a pipe nobody drains.
class PipeTransport : public Transport {
 public:
  ~PipeTransport() override;
  PipeTransport(const PipeTransport&) = delete;
  PipeTransport& operator=(const PipeTransport&) = delete;

  /// Starts `program` with `argv` (null-terminated, `argv[0]` is the program name) and takes over its
  /// stdin and stdout. The child inherits the environment and stderr.
  ///
  /// `limits` are applied in the child between fork and exec; if one cannot be applied the child
  /// refuses to exec and `SpawnResult::error` names the limit. That is deliberate: a plugin running
  /// without the limits its supervisor believed it had is worse than a plugin that did not start.
  /// On Windows no limit can be applied yet - `SpawnResult::limits_applied` says so, and the caller
  /// can ask `sandbox_supported()` before it promises anything.
  /// `policy` confines what the plugin may *reach* (files, sockets) and is applied in the same child,
  /// right after the limits. The directory holding `program` is added to the read-only list by
  /// `spawn` itself: the exec below needs `EXECUTE` on the binary, and a policy that forgot that would
  /// look like a broken plugin instead of a policy bug. A policy that cannot be enforced stops the
  /// plugin unless `policy.require` is false.
  static SpawnResult spawn(const char* program, const char* const* argv,
                           const SandboxLimits& limits = SandboxLimits{},
                           const SandboxPolicy& policy = SandboxPolicy{});

  std::uint32_t receive(std::uint8_t* out, std::uint32_t capacity) override;
  bool send(const std::uint8_t* bytes, std::uint32_t count) override;
  bool alive() const override;

  /// Closes the plugin's stdin, waits `grace_ms` for it to exit, then asks with SIGTERM, then kills.
  /// On Windows the last two steps are one: TerminateProcess. Idempotent; the destructor calls it
  /// with a short grace period.
  void stop(std::uint32_t grace_ms);

  /// The process id, or -1 when nothing was started. For logs and tests, not for control flow.
  int child_pid() const { return pid_; }

  /// The exit code once the child has been reaped, or -1 while it runs (or when a signal took it).
  int exit_code() const { return exit_code_; }

  /// The signal that killed the child, or 0 when it exited on its own terms (or is still running).
  /// "Started, then gone" is not a diagnosis: a plugin that exits 2 failed its first write, one that
  /// was killed with SIGKILL was killed by somebody - and on a runner nobody can log into, this
  /// number is the difference between a policy bug and a platform one.
  int term_signal() const { return term_signal_; }

  /// Whether the read end has seen end-of-file: the child closed its stdout, so nothing more will
  /// ever arrive on this pipe.
  bool at_end_of_file() const { return eof_; }

 private:
  PipeTransport() = default;

#if defined(_WIN32)
  // Unnamed `HANDLE`s, kept as `void*` so that <windows.h> stays out of this header: every test and
  // the host itself include it, and a header that drags in `min`/`max` macros is a header that
  // breaks somebody else's build.
  void* read_handle_ = nullptr;     ///< the plugin's stdout
  void* write_handle_ = nullptr;    ///< the plugin's stdin
  void* process_handle_ = nullptr;  ///< from CreateProcessW, for waiting, exiting and terminating
  void* job_handle_ = nullptr;      ///< the job the plugin runs in, or null when nothing was limited
#else
  int read_fd_ = -1;
  int write_fd_ = -1;
#endif
  int pid_ = -1;
  mutable bool reaped_ = false;
  mutable int exit_code_ = -1;
  mutable int term_signal_ = 0;
  mutable bool eof_ = false;
};

/// The link the supervisor drives: a plugin process plus the host that talks to it.
///
/// The supervisor's decision logic has no clock - every time comes from its caller. This class is
/// the other half, so it *may* read one: `start` waits for the plugin's HELLO for a bounded moment,
/// and `stop` gives the process a grace period. That is I/O waiting, not policy, and keeping it here
/// is what keeps the policy testable at the millisecond.
class PipePlugin : public PluginLink {
 public:
  /// `program` is started on every start; `manifest` is what the plugin is expected to announce, and
  /// is what the handshake uses (a plugin that announces something else is not this plugin).
  PipePlugin(std::string program, PluginManifest manifest, const HostLimits& limits = HostLimits{},
             const SandboxLimits& sandbox = default_plugin_limits());
  ~PipePlugin() override;
  PipePlugin(const PipePlugin&) = delete;
  PipePlugin& operator=(const PipePlugin&) = delete;

  /// Where finished calls are reported. Not owned; may be null, in which case replies are dropped.
  void set_sink(ReplySink* sink) { sink_ = sink; }

  /// Arguments for the child (after `argv[0]`), for the tests and for plugins that take flags.
  void set_arguments(std::vector<std::string> arguments) { arguments_ = std::move(arguments); }

  /// What the plugin may reach. Default: nothing is asked for, which keeps a host that has not opted
  /// into isolation exactly as it was. The last report of a start is available for the log.
  void set_policy(const SandboxPolicy& policy) { policy_ = policy; }
  const IsolationReport& isolation() const { return isolation_; }

  bool start() override;
  void stop() override;
  bool alive() const override;
  bool ping() override;
  std::uint32_t pump(std::uint64_t now_ms, std::uint32_t byte_budget) override;
  std::uint64_t last_frame_ms() const override;
  bool busy() const override;

  /// The host of the current run; null between runs. For calls, and for its statistics.
  Host* host() { return host_.get(); }
  /// The process id of the current run, or -1.
  int child_pid() const;
  /// How often the program was started, including failed attempts.
  std::uint32_t start_attempts() const { return start_attempts_; }

 private:
  std::string program_;
  std::vector<std::string> arguments_;
  PluginManifest manifest_;
  HostLimits limits_;
  SandboxLimits sandbox_;
  SandboxPolicy policy_;
  IsolationReport isolation_;
  ReplySink* sink_ = nullptr;
  std::unique_ptr<PipeTransport> transport_;
  std::unique_ptr<Host> host_;
  std::uint32_t start_attempts_ = 0;
};

}  // namespace sculper::plugins
