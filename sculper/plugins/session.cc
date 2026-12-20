// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "session.h"

#include <chrono>
#include <thread>

namespace sculper::plugins {
namespace {

std::uint64_t now_ms() {
  using namespace std::chrono;
  return static_cast<std::uint64_t>(
      duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void nap() { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }

/// Reads one whole frame within `timeout_ms`. The plugin announces itself unprompted, so this is the
/// only read in the session that happens before anything was sent.
bool read_frame(PipeTransport& transport, std::uint32_t timeout_ms, const HostLimits& limits,
                FrameHeader* header, std::vector<std::uint8_t>* payload) {
  const std::uint64_t deadline = now_ms() + timeout_ms;
  std::vector<std::uint8_t> buffer(kFrameHeaderBytes + limits.max_payload_bytes);
  std::uint32_t fill = 0;
  while (now_ms() <= deadline) {
    const std::uint32_t got =
        transport.receive(buffer.data() + fill, static_cast<std::uint32_t>(buffer.size()) - fill);
    if (got > 0) fill += got;

    if (fill >= kFrameHeaderBytes && decode_header(buffer.data(), fill, header)) {
      if (check_frame(*header, limits.max_payload_bytes) != FrameVerdict::kOk) return false;
      const std::uint32_t needed = kFrameHeaderBytes + header->payload_bytes;
      if (fill >= needed) {
        payload->assign(buffer.begin() + static_cast<std::ptrdiff_t>(kFrameHeaderBytes),
                        buffer.begin() + static_cast<std::ptrdiff_t>(needed));
        return true;
      }
    }
    if (!transport.alive() && got == 0) return false;
    nap();
  }
  return false;
}

/// Captures the one reply a blocking call waits for. The protocol's own sink interface is
/// callback-based because a host delivers replies to many callers; a session has exactly one.
class BlockingSink : public ReplySink {
 public:
  void on_reply(CallId, const std::uint8_t* payload, std::uint32_t bytes) override {
    payload_.assign(payload, payload + bytes);
    outcome_ = CallOutcome::kOk;
    finished_ = true;
  }
  void on_failure(CallId, CallOutcome reason) override {
    outcome_ = reason;
    finished_ = true;
  }

  std::vector<std::uint8_t> payload_;
  CallOutcome outcome_ = CallOutcome::kPending;
  bool finished_ = false;
};

}  // namespace

const CapabilitySet PluginSession::none_{};

PluginSession::~PluginSession() { close(); }

const HostStats& PluginSession::stats() const {
  static const HostStats empty{};
  return host_ ? host_->stats() : empty;
}

PluginSession PluginSession::open(const LaunchPlan& plan, const LaunchRequest& request,
                                  const SessionSettings& settings) {
  PluginSession session;
  session.settings_ = settings;

  LaunchOutcome launched = launch_plugin(plan, request);
  session.report_.isolation = launched.spawn.isolation;
  if (!launched.started) {
    session.report_.reason = launched.reason;
    return session;
  }
  session.transport_ = std::move(launched.spawn.transport);

  FrameHeader header;
  std::vector<std::uint8_t> hello;
  if (!read_frame(*session.transport_, settings.hello_timeout_ms, settings.limits, &header,
                  &hello)) {
    session.report_.reason =
        session.transport_->alive()
            ? "the plugin did not announce itself within the deadline"
            : "the plugin died before it announced itself";
    session.report_.exit_code = session.transport_->exit_code();
    return session;
  }
  if (header.type != FrameType::kHello) {
    session.report_.reason = "the first frame was not a HELLO";
    return session;
  }

  session.host_ = std::make_unique<Host>(settings.limits, session.transport_.get());
  // The plan said what this plugin may be; the HELLO says what it claims to be. The second may be a
  // subset of the first and nothing else.
  session.host_->require_capabilities(plan.granted);
  session.report_.handshake =
      session.host_->handshake_from_hello(hello.data(), static_cast<std::uint32_t>(hello.size()));
  if (!session.report_.handshake.accepted) {
    const std::uint32_t extra = session.report_.handshake.unrequested_capabilities;
    if (extra != 0) {
      // Its own sentence, because this one has an author on the other end: the plugin announced more
      // than its descriptor promised, and the fix is in the plugin, not in the host's version.
      session.report_.reason = "the plugin announced " + std::to_string(extra) +
                               " capability(ies) the plan did not grant";
    } else {
      session.report_.reason = "the handshake was refused";
    }
    return session;
  }

  session.report_.opened = true;
  return session;
}

CallOutcome PluginSession::call(RequestType type, const std::uint8_t* payload, std::uint32_t bytes,
                                std::vector<std::uint8_t>* reply) {
  if (!report_.opened || !host_ || closed_) return CallOutcome::kNotReady;

  const HostStats before = host_->stats();
  const CallId call = host_->call(type, payload, bytes, now_ms());
  if (!call.valid()) {
    // The host refused before a byte moved; its counters say why, and it is not a plugin failure.
    // `Host::outcome` cannot answer for a call that never got an id, so the refusal is read off the
    // counter that moved - otherwise a refusal would come back as "still pending", the worst of the
    // possible answers to a caller that is about to wait for it.
    ++report_.calls_refused;
    const HostStats after = host_->stats();
    if (after.refused_capability != before.refused_capability) return CallOutcome::kRefusedCapability;
    if (after.too_large != before.too_large) return CallOutcome::kTooLarge;
    if (after.refused_full != before.refused_full) return CallOutcome::kRefusedFull;
    if (after.plugin_gone != before.plugin_gone) return CallOutcome::kPluginGone;
    return CallOutcome::kNotReady;
  }

  BlockingSink sink;
  const std::uint64_t deadline = now_ms() + settings_.call_timeout_ms;
  while (!sink.finished_ && now_ms() <= deadline) {
    host_->poll(now_ms(), settings_.poll_budget, &sink);
    if (!sink.finished_) nap();
  }

  if (!sink.finished_) {
    // The clock ran out: the host marks it on its next poll, and the call is reported as what it is.
    host_->poll(deadline, settings_.poll_budget, &sink);
    if (!sink.finished_) {
      ++report_.calls_failed;
      return CallOutcome::kTimeout;
    }
  }

  if (sink.outcome_ == CallOutcome::kOk) {
    ++report_.calls_ok;
    if (reply != nullptr) *reply = std::move(sink.payload_);
  } else {
    ++report_.calls_failed;
  }
  return sink.outcome_;
}

void PluginSession::close() {
  if (closed_) return;
  closed_ = true;
  if (transport_) {
    transport_->stop(settings_.stop_grace_ms);
    report_.exit_code = transport_->exit_code();
  }
}

}  // namespace sculper::plugins
