// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// One plugin, from "start it" to "it answered": the object a host holds.
//
// Everything below this header exists and is tested on its own - the plan decides what may run, the
// launcher starts it, the transport moves bytes, the protocol state machine decides what a call may
// do. What no test could show is the *sequence*, because the sequence only exists when all four are
// present at once: start the process, read the HELLO it sends on its own, decode it, negotiate, and
// only then is a call allowed to leave. `test_pipe` grew that sequence by hand at the top of five
// tests; this is the same code once, and the tests use it instead.
//
// The rules it adds to the parts:
//
//  * **Nothing is called before the handshake, and the handshake has a deadline.** A plugin that
//    starts and never announces itself is not a plugin; waiting for it forever is a host that appears
//    hung. `hello_timeout_ms` is the difference between "not a plugin" and "a hang".
//
//  * **A call blocks, and the clock is the caller's.** The protocol is deliberately non-blocking (a
//    frame budget, a poll, a sink), because a render loop cannot wait. A host that wants to wait -
//    importing a file, evaluating a material - needs the opposite, and getting it wrong there is how
//    a plugin that stops answering locks the application. `call` sends, polls, and gives up at
//    `call_timeout_ms` with `kTimeout`, counted by the host like every other refusal.
//
//  * **A refused plan starts no process.** `open` is the only entry point and it goes through
//    `launch_plugin`, so a caller cannot build a session around a plugin the plan refused.
//
//  * **Closing is idempotent and says what it did.** `close` stops the process with a grace period
//    and reports the exit code; calling it twice is not an error, because a destructor runs it too.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "host.h"
#include "launcher.h"
#include "pipe.h"

namespace sculper::plugins {

struct SessionSettings {
  HostLimits limits{};
  std::uint32_t hello_timeout_ms = 5000;  ///< how long the plugin has to announce itself
  std::uint32_t call_timeout_ms = 5000;   ///< how long one blocking call may take
  std::uint32_t poll_budget = 64 * 1024;  ///< bytes read per poll
  std::uint32_t stop_grace_ms = 500;
};

/// What the session is and what it did. Filled in as it goes; valid after `open` returned.
struct SessionReport {
  bool opened = false;
  std::string reason;  ///< why not, when `opened` is false
  HandshakeReport handshake;
  IsolationReport isolation;
  std::uint32_t calls_ok = 0;
  std::uint32_t calls_refused = 0;  ///< the host refused before sending (capability, slot, size)
  std::uint32_t calls_failed = 0;   ///< timeout, death, malformed reply
  int exit_code = -1;               ///< after `close`; -1 before, or when a signal took the child
};

class PluginSession {
 public:
  /// Starts the plugin the plan allows and negotiates with it. Never throws; check `ok()`.
  static PluginSession open(const LaunchPlan& plan, const LaunchRequest& request,
                            const SessionSettings& settings = SessionSettings{});

  PluginSession(PluginSession&&) = default;
  PluginSession& operator=(PluginSession&&) = default;
  PluginSession(const PluginSession&) = delete;
  PluginSession& operator=(const PluginSession&) = delete;
  ~PluginSession();  // closes, so a session that is dropped does not leak a process

  bool ok() const { return report_.opened; }
  const SessionReport& report() const { return report_; }
  const CapabilitySet& capabilities() const { return host_ ? host_->capabilities() : none_; }
  const HostStats& stats() const;
  PipeTransport* transport() const { return transport_.get(); }
  const SessionSettings& settings() const { return settings_; }

  /// Sends one request and waits for its answer. On success `reply` holds the payload. A refusal
  /// (no capability, not ready, too large) never reaches the plugin and is counted.
  CallOutcome call(RequestType type, const std::uint8_t* payload, std::uint32_t bytes,
                   std::vector<std::uint8_t>* reply);

  /// Stops the plugin. Idempotent; the destructor calls it.
  void close();

 private:
  PluginSession() = default;

  static const CapabilitySet none_;

  std::unique_ptr<PipeTransport> transport_;
  std::unique_ptr<Host> host_;
  SessionSettings settings_{};
  SessionReport report_{};
  bool closed_ = false;
};

}  // namespace sculper::plugins
