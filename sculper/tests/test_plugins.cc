// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the plugin protocol and the host's call table.
//
// The claims: a frame has the 16 bytes it says it has and refuses to be decoded from less, the
// protocol is negotiated down and never up, a call that needs a capability the plugin did not
// declare never reaches the wire, a call id is never reused so a late answer cannot be delivered to
// the next caller of the same slot, timeouts are decided by the caller's clock, a plugin that dies
// fails its calls instead of hanging them, a malformed stream is counted and survived, and none of
// it allocates after the constructor.
//
// Run: make -C sculper/tests test

#include "../plugins/host.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using sculper::plugins::CallId;
using sculper::plugins::CallOutcome;
using sculper::plugins::call_outcome_name;
using sculper::plugins::Capability;
using sculper::plugins::CapabilitySet;
using sculper::plugins::check_frame;
using sculper::plugins::decode_header;
using sculper::plugins::encode_frame;
using sculper::plugins::FrameHeader;
using sculper::plugins::FrameType;
using sculper::plugins::FrameVerdict;
using sculper::plugins::HandshakeReport;
using sculper::plugins::Host;
using sculper::plugins::HostLimits;
using sculper::plugins::HostStats;
using sculper::plugins::kFrameHeaderBytes;
using sculper::plugins::kHostProtocol;
using sculper::plugins::decode_handshake_reply;
using sculper::plugins::encode_handshake_reply;
using sculper::plugins::encode_manifest;
using sculper::plugins::HandshakeReplyPayload;
using sculper::plugins::HandshakeStatus;
using sculper::plugins::kHandshakeReplyBytes;
using sculper::plugins::kManifestBytes;
using sculper::plugins::ManifestVerdict;
using sculper::plugins::decode_manifest;
using sculper::plugins::kProtocolMagic;
using sculper::plugins::PluginManifest;
using sculper::plugins::ProtocolVersion;
using sculper::plugins::ReplySink;
using sculper::plugins::RequestType;
using sculper::plugins::required_capability;
using sculper::plugins::Transport;

namespace {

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

/// A plugin process that is two byte arrays. Everything the host does to a real pipe it does to
/// this: the point of the abstraction is that no test needs a fork, a socket or a scheduler.
class FakeTransport : public Transport {
 public:
  std::uint32_t receive(std::uint8_t* out, std::uint32_t capacity) override {
    const std::size_t available = inbox.size() - inbox_position;
    const std::uint32_t take =
        static_cast<std::uint32_t>(std::min<std::size_t>(available, capacity));
    for (std::uint32_t index = 0; index < take; ++index) out[index] = inbox[inbox_position + index];
    inbox_position += take;
    return take;
  }

  bool send(const std::uint8_t* bytes, std::uint32_t count) override {
    if (!open) return false;
    sent.insert(sent.end(), bytes, bytes + count);
    ++frames_sent;
    return true;
  }

  bool alive() const override { return open; }

  /// Queues one frame for the host to read.
  void queue(FrameType type, std::uint32_t id, const std::vector<std::uint8_t>& payload) {
    FrameHeader header;
    header.type = type;
    header.id = id;
    header.payload_bytes = static_cast<std::uint32_t>(payload.size());
    std::vector<std::uint8_t> bytes(kFrameHeaderBytes + payload.size());
    const std::size_t written =
        encode_frame(header, payload.empty() ? nullptr : payload.data(), bytes.size(), bytes.data());
    bytes.resize(written);
    inbox.insert(inbox.end(), bytes.begin(), bytes.end());
  }

  void queue_raw(const std::vector<std::uint8_t>& bytes) {
    inbox.insert(inbox.end(), bytes.begin(), bytes.end());
  }

  std::vector<std::uint8_t> inbox;
  std::size_t inbox_position = 0;
  std::vector<std::uint8_t> sent;
  std::uint32_t frames_sent = 0;
  bool open = true;
};

/// Captures what the host reported. A real shell forwards it into the scene; a test counts it.
class RecordingSink : public ReplySink {
 public:
  void on_reply(CallId call, const std::uint8_t* payload, std::uint32_t bytes) override {
    ++replies;
    last_call = call;
    last_payload.assign(payload, payload + bytes);
  }
  void on_failure(CallId call, CallOutcome reason) override {
    ++failures;
    last_failure = reason;
    last_failed_call = call;
  }

  std::uint32_t replies = 0;
  std::uint32_t failures = 0;
  CallId last_call{};
  CallId last_failed_call{};
  std::vector<std::uint8_t> last_payload;
  CallOutcome last_failure = CallOutcome::kPending;
};

PluginManifest manifest_with(std::uint16_t minor, const std::vector<Capability>& capabilities) {
  PluginManifest manifest;
  manifest.version = ProtocolVersion{1, minor};
  manifest.plugin_id = 42;
  for (const Capability capability : capabilities) manifest.capabilities.add(capability);
  return manifest;
}

PluginManifest full_manifest() {
  return manifest_with(2, {Capability::kGeometry, Capability::kShading, Capability::kSceneRead,
                           Capability::kSceneWrite, Capability::kUiPanel});
}

std::vector<std::uint8_t> bytes_of(std::initializer_list<std::uint8_t> values) {
  return std::vector<std::uint8_t>(values.begin(), values.end());
}

// ---------------------------------------------------------------------------------------------
// The wire format
// ---------------------------------------------------------------------------------------------

void test_a_frame_is_a_header_and_a_payload() {
  const std::vector<std::uint8_t> payload = bytes_of({1, 2, 3, 4, 5});
  FrameHeader header;
  header.type = FrameType::kCall;
  header.flags = 0x1234;
  header.id = 0xDEADBEEF;
  header.payload_bytes = 5;

  std::uint8_t buffer[64]{};
  const std::size_t written = encode_frame(header, payload.data(), sizeof(buffer), buffer);
  CHECK(written == kFrameHeaderBytes + 5);
  // Little-endian, field by field: magic, type, flags, id, length.
  CHECK(buffer[0] == 0x53 && buffer[1] == 0x43 && buffer[2] == 0x4C && buffer[3] == 0x50);  // "SCLP"
  CHECK(buffer[4] == 3 && buffer[5] == 0);  // kCall
  CHECK(buffer[6] == 0x34 && buffer[7] == 0x12);
  CHECK(buffer[8] == 0xEF && buffer[12] == 5);
  CHECK(std::memcmp(buffer + kFrameHeaderBytes, payload.data(), payload.size()) == 0);

  FrameHeader decoded;
  CHECK(decode_header(buffer, written, &decoded));
  CHECK(decoded.magic == kProtocolMagic);
  CHECK(decoded.type == FrameType::kCall);
  CHECK(decoded.flags == 0x1234);
  CHECK(decoded.id == 0xDEADBEEF);
  CHECK(decoded.payload_bytes == 5);
}

void test_a_short_buffer_is_refused_rather_than_read_past() {
  std::uint8_t buffer[16]{};
  FrameHeader decoded;
  CHECK(!decode_header(buffer, 0, &decoded));
  CHECK(!decode_header(buffer, 15, &decoded));
  CHECK(decode_header(buffer, 16, &decoded));

  // The encoder refuses a buffer it would overflow, and a null payload with a length.
  FrameHeader header;
  header.payload_bytes = 8;
  std::uint8_t small[23]{};
  CHECK(encode_frame(header, bytes_of({1, 2, 3, 4, 5, 6, 7, 8}).data(), sizeof(small), small) == 0);
  CHECK(encode_frame(header, nullptr, 64, small) == 0);
  std::uint8_t big[64]{};
  CHECK(encode_frame(header, nullptr, 0, big) == 0);
}

void test_a_header_is_checked_before_it_is_believed() {
  FrameHeader header;
  header.type = FrameType::kHeartbeat;
  header.payload_bytes = 16;
  CHECK(check_frame(header, 1024) == FrameVerdict::kOk);

  FrameHeader bad_magic;
  bad_magic.magic = 0x12345678u;
  CHECK(check_frame(bad_magic, 1024) == FrameVerdict::kBadMagic);

  FrameHeader bad_type;
  bad_type.type = static_cast<FrameType>(0);
  CHECK(check_frame(bad_type, 1024) == FrameVerdict::kUnknownType);
  bad_type.type = static_cast<FrameType>(9);
  CHECK(check_frame(bad_type, 1024) == FrameVerdict::kUnknownType);

  FrameHeader too_big;
  too_big.payload_bytes = 4096;
  CHECK(check_frame(too_big, 1024) == FrameVerdict::kTooLarge);
  // Every frame type the protocol defines is accepted.
  for (std::uint16_t type = 1; type <= 6; ++type) {
    FrameHeader valid;
    valid.type = static_cast<FrameType>(type);
    CHECK(check_frame(valid, 1024) == FrameVerdict::kOk);
  }
}

void test_every_request_knows_its_capability() {
  CHECK(required_capability(RequestType::kAddMesh) == Capability::kGeometry);
  CHECK(required_capability(RequestType::kEvaluateMaterial) == Capability::kShading);
  CHECK(required_capability(RequestType::kQueryScene) == Capability::kSceneRead);
  CHECK(required_capability(RequestType::kModifyScene) == Capability::kSceneWrite);
  CHECK(required_capability(RequestType::kDrawPanel) == Capability::kUiPanel);

  CapabilitySet set;
  CHECK(set.mask() == 0);
  CHECK(set.add(Capability::kShading));
  CHECK(!set.add(Capability::kShading));  // twice is not twice
  CHECK(set.add(Capability::kNetwork));
  CHECK(set.count() == 2);
  CHECK(set.has(Capability::kShading));
  CHECK(set.has(Capability::kNetwork));
  CHECK(!set.has(Capability::kGeometry));
  CHECK(!set.has(static_cast<Capability>(99)));
  CHECK(!set.add(static_cast<Capability>(99)));
}

// ---------------------------------------------------------------------------------------------
// Handshake
// ---------------------------------------------------------------------------------------------

void test_the_version_is_negotiated_down_and_never_up() {
  FakeTransport transport;
  Host host(HostLimits{}, &transport);

  // A plugin that speaks exactly what the host speaks, and one that speaks an older minor.
  HandshakeReport report = host.handshake(manifest_with(0, {}));
  CHECK(report.accepted);
  CHECK(!report.version_skew && !report.major_mismatch && report.bad_limits == 0);
  CHECK(report.agreed == (ProtocolVersion{1, 0}));
  CHECK(host.ready());
  CHECK(host.agreed_version() == (ProtocolVersion{1, 0}));

  Host newer(HostLimits{}, &transport);
  CHECK(newer.handshake(manifest_with(2, {})).agreed == (ProtocolVersion{1, 2}));
  Host newest(HostLimits{}, &transport);
  CHECK(newest.handshake(manifest_with(3, {})).agreed == (ProtocolVersion{1, 3}));

  // A minor the host does not speak is a refusal, not a silent downgrade.
  Host future(HostLimits{}, &transport);
  const HandshakeReport future_report = future.handshake(manifest_with(4, {}));
  CHECK(!future_report.accepted);
  CHECK(future_report.version_skew);
  CHECK(!future.ready());

  // A different major version is not negotiable at all.
  PluginManifest other_major = manifest_with(0, {});
  other_major.version = ProtocolVersion{2, 0};
  Host major(HostLimits{}, &transport);
  const HandshakeReport major_report = major.handshake(other_major);
  CHECK(!major_report.accepted);
  CHECK(major_report.major_mismatch);
  CHECK(!major.ready());
}

void test_a_refused_handshake_leaves_a_host_that_can_do_nothing() {
  FakeTransport transport;
  Host host(HostLimits{}, &transport);
  PluginManifest manifest = manifest_with(9, {Capability::kSceneWrite});
  CHECK(!host.handshake(manifest).accepted);
  CHECK(!host.ready());

  const std::vector<std::uint8_t> payload = bytes_of({1});
  const CallId call = host.call(RequestType::kModifyScene, payload.data(), 1, 0);
  CHECK(!call.valid());
  CHECK(host.stats().not_ready == 1);
  CHECK(transport.sent.empty());  // nothing left the host
}

void test_a_plugin_may_announce_less_than_it_was_granted_but_never_more() {
  FakeTransport transport;

  // What the plan granted this plugin: geometry and reading the scene. It may use both, or fewer.
  CapabilitySet granted;
  granted.add(Capability::kGeometry);
  granted.add(Capability::kSceneRead);

  // 1. The plugin announces exactly what its descriptor promised.
  {
    Host host(HostLimits{}, &transport);
    host.require_capabilities(granted);
    const HandshakeReport report =
        host.handshake(manifest_with(1, {Capability::kGeometry, Capability::kSceneRead}));
    CHECK(report.accepted);
    CHECK(report.unrequested_capabilities == 0);
    CHECK(host.ready());
    CHECK(host.capabilities().count() == 2);
  }

  // 2. A subset is a plugin that declared more than it uses - honest, and accepted.
  {
    Host host(HostLimits{}, &transport);
    host.require_capabilities(granted);
    CHECK(host.handshake(manifest_with(1, {Capability::kGeometry})).accepted);
    CHECK(host.capabilities().count() == 1);
    CHECK(!host.capabilities().has(Capability::kSceneRead));  // it did not claim it, so not offered
  }

  // 3. One capability more than the plan granted is an escalation, and the only thing the plugin
  //    gets to decide is what it *asked* for: the refusal comes before any call can be made.
  {
    Host host(HostLimits{}, &transport);
    host.require_capabilities(granted);
    const HandshakeReport report =
        host.handshake(manifest_with(1, {Capability::kGeometry, Capability::kSceneRead,
                                        Capability::kSceneWrite}));
    CHECK(!report.accepted);
    CHECK(report.unrequested_capabilities == 1);
    CHECK(!report.version_skew && !report.major_mismatch);  // the version was fine; the claim was not
    CHECK(!host.ready());
    CHECK(host.capabilities().count() == 0);  // nothing is believed from a refused plugin
    CHECK(host.stats().capability_escalations == 1);
    const std::vector<std::uint8_t> payload = bytes_of({1});
    CHECK(!host.call(RequestType::kModifyScene, payload.data(), 1, 0).valid());
    CHECK(host.stats().not_ready == 1);
    CHECK(transport.sent.empty());  // and nothing left the host
  }

  // 4. Three more is three: the count is what the sentence says it is.
  {
    Host host(HostLimits{}, &transport);
    host.require_capabilities(granted);
    const HandshakeReport report = host.handshake(full_manifest());
    CHECK(!report.accepted);
    CHECK(report.unrequested_capabilities == 3);
  }

  // 5. Nothing required, nothing checked - the older call paths keep working until they have a plan.
  {
    Host host(HostLimits{}, &transport);
    CHECK(host.handshake(full_manifest()).accepted);
    CHECK(host.ready());
  }
}

void test_broken_limits_are_reported_at_construction() {
  FakeTransport transport;
  for (const std::uint32_t in_flight : {0u, 257u}) {
    HostLimits limits;
    limits.max_in_flight = in_flight;
    Host host(limits, &transport);
    const HandshakeReport report = host.handshake(manifest_with(0, {}));
    CHECK(!report.accepted);
    CHECK(report.bad_limits == 1);
    CHECK(!host.ready());
  }
  for (const std::uint32_t payload : {1u, 5u * 1024u * 1024u}) {
    HostLimits limits;
    limits.max_payload_bytes = payload;
    Host host(limits, &transport);
    CHECK(host.handshake(manifest_with(0, {})).bad_limits == 1);
  }
  for (const std::uint32_t timeout : {0u, 60001u}) {
    HostLimits limits;
    limits.call_timeout_ms = timeout;
    Host host(limits, &transport);
    CHECK(host.handshake(manifest_with(0, {})).bad_limits == 1);
  }
  // A version the host does not speak is clamped, and the host says so.
  HostLimits limits;
  limits.version = ProtocolVersion{1, 9};
  Host host(limits, &transport);
  CHECK(host.handshake(manifest_with(0, {})).bad_limits == 1);
  CHECK(host.limits().version == kHostProtocol);
}

// ---------------------------------------------------------------------------------------------
// Calls
// ---------------------------------------------------------------------------------------------

void test_a_call_without_its_capability_never_reaches_the_wire() {
  FakeTransport transport;
  Host host(HostLimits{}, &transport);
  CHECK(host.handshake(manifest_with(1, {Capability::kSceneRead})).accepted);

  const std::vector<std::uint8_t> payload = bytes_of({9, 9, 9});
  const CallId refused = host.call(RequestType::kModifyScene, payload.data(), 3, 0);
  CHECK(!refused.valid());
  CHECK(host.stats().refused_capability == 1);
  CHECK(host.stats().calls_sent == 0);
  CHECK(transport.sent.empty());  // the cheapest possible refusal: no bytes, no process wake-up

  // The capability it did declare works, and the frame carries the payload unchanged.
  const CallId accepted = host.call(RequestType::kQueryScene, payload.data(), 3, 0);
  CHECK(accepted.valid());
  CHECK(host.stats().calls_sent == 1);
  CHECK(transport.sent.size() == kFrameHeaderBytes + 3);
  CHECK(transport.sent[4] == static_cast<std::uint8_t>(FrameType::kCall));
  CHECK(std::memcmp(transport.sent.data() + kFrameHeaderBytes, payload.data(), 3) == 0);
  CHECK(host.in_flight() == 1);
  CHECK(host.stats().bytes_out == kFrameHeaderBytes + 3);

  // A request type this host does not know is refused too: it maps to a capability nobody declares.
  const CallId unknown = host.call(static_cast<RequestType>(77), payload.data(), 3, 0);
  CHECK(!unknown.valid());
  CHECK(host.stats().refused_capability == 2);
}

void test_an_answer_finds_its_call() {
  FakeTransport transport;
  Host host(HostLimits{}, &transport);
  CHECK(host.handshake(full_manifest()).accepted);

  const std::vector<std::uint8_t> request = bytes_of({1, 2, 3});
  const CallId call = host.call(RequestType::kAddMesh, request.data(), 3, 1000);
  CHECK(call.valid());
  CHECK(host.outcome(call) == CallOutcome::kPending);
  CHECK(host.in_flight() == 1);

  transport.queue(FrameType::kReply, call.value, bytes_of({7, 8}));
  RecordingSink sink;
  CHECK(host.poll(1001, 1024, &sink) == 1);
  CHECK(sink.replies == 1);
  CHECK(sink.last_call == call);
  CHECK(sink.last_payload == bytes_of({7, 8}));
  CHECK(host.outcome(call) == CallOutcome::kOk);
  CHECK(host.stats().calls_completed == 1);
  CHECK(host.stats().bytes_in == kFrameHeaderBytes + 2);
  CHECK(host.in_flight() == 0);
  CHECK(call_outcome_name(CallOutcome::kOk) != nullptr);

  // An error frame is an answer too, with a different outcome.
  const CallId second = host.call(RequestType::kAddMesh, request.data(), 3, 1002);
  transport.queue(FrameType::kError, second.value, bytes_of({0xEE}));
  CHECK(host.poll(1003, 1024, &sink) == 1);
  CHECK(host.outcome(second) == CallOutcome::kError);
  CHECK(sink.replies == 2);  // the payload of an error is still the plugin's answer
}

void test_a_late_answer_is_not_delivered_to_the_next_caller() {
  FakeTransport transport;
  HostLimits limits;
  limits.call_timeout_ms = 10;
  limits.max_in_flight = 1;  // one slot, so the second call is guaranteed to reuse the first one's
  Host host(limits, &transport);
  CHECK(host.handshake(full_manifest()).accepted);
  const std::vector<std::uint8_t> payload = bytes_of({1});

  const CallId first = host.call(RequestType::kQueryScene, payload.data(), 1, 0);
  CHECK(first.valid());
  CHECK(first.slot() == 0);

  // The call times out; the plugin answers anyway, one millisecond later.
  RecordingSink sink;
  CHECK(host.poll(11, 1024, &sink) == 1);
  CHECK(sink.failures == 1);
  CHECK(sink.last_failure == CallOutcome::kTimeout);
  CHECK(host.stats().timeouts == 1);
  CHECK(host.outcome(first) == CallOutcome::kTimeout);
  CHECK(host.in_flight() == 0);

  // A new call takes slot 0 again, with a different id.
  const CallId second = host.call(RequestType::kQueryScene, payload.data(), 1, 12);
  CHECK(second.valid());
  CHECK(second.slot() == 0);
  CHECK(second.value != first.value);
  CHECK(host.outcome(first) == CallOutcome::kPending);  // the old id is simply not that call anymore

  transport.queue(FrameType::kReply, first.value, bytes_of({0xAA}));
  CHECK(host.poll(13, 1024, &sink) == 0);
  CHECK(host.stats().stale_replies == 1);
  CHECK(sink.replies == 0);  // the stale answer was thrown away, not handed to `second`
  CHECK(host.outcome(second) == CallOutcome::kPending);

  transport.queue(FrameType::kReply, second.value, bytes_of({0xBB}));
  CHECK(host.poll(14, 1024, &sink) == 1);
  CHECK(sink.replies == 1);
  CHECK(sink.last_payload == bytes_of({0xBB}));
  CHECK(host.outcome(second) == CallOutcome::kOk);
}

void test_the_table_refuses_instead_of_growing() {
  FakeTransport transport;
  HostLimits limits;
  limits.max_in_flight = 2;
  Host host(limits, &transport);
  CHECK(host.handshake(full_manifest()).accepted);
  const std::vector<std::uint8_t> payload = bytes_of({1});

  const CallId first = host.call(RequestType::kAddMesh, payload.data(), 1, 0);
  const CallId second = host.call(RequestType::kAddMesh, payload.data(), 1, 0);
  CHECK(first.valid() && second.valid());
  CHECK(first.value != second.value);
  const std::size_t sent_before = transport.sent.size();
  const CallId third = host.call(RequestType::kAddMesh, payload.data(), 1, 0);
  CHECK(!third.valid());
  CHECK(host.stats().refused_full == 1);
  CHECK(transport.sent.size() == sent_before);  // a refusal costs no bytes
  CHECK(host.in_flight() == 2);
  CHECK(host.stats().max_in_flight_seen == 2);

  // Free one, and the next call gets a slot.
  RecordingSink sink;
  transport.queue(FrameType::kReply, first.value, bytes_of({1}));
  CHECK(host.poll(1, 1024, &sink) == 1);
  CHECK(host.call(RequestType::kAddMesh, payload.data(), 1, 2).valid());
  CHECK(host.stats().refused_full == 1);
}

void test_a_dead_plugin_fails_its_calls_instead_of_hanging_them() {
  FakeTransport transport;
  Host host(HostLimits{}, &transport);
  CHECK(host.handshake(full_manifest()).accepted);
  const std::vector<std::uint8_t> payload = bytes_of({1});

  const CallId first = host.call(RequestType::kAddMesh, payload.data(), 1, 0);
  const CallId second = host.call(RequestType::kQueryScene, payload.data(), 1, 0);
  CHECK(first.valid() && second.valid());

  transport.open = false;  // the process died between two frames
  RecordingSink sink;
  const std::uint32_t finished = host.poll(1, 1024, &sink);
  CHECK(finished == 2);
  CHECK(sink.failures == 2);
  CHECK(sink.last_failure == CallOutcome::kPluginGone);
  CHECK(host.stats().plugin_gone == 2);
  CHECK(host.in_flight() == 0);
  CHECK(host.outcome(first) == CallOutcome::kPluginGone);

  // And a call after the death is refused before anything is written.
  const CallId third = host.call(RequestType::kAddMesh, payload.data(), 1, 2);
  CHECK(!third.valid());
  CHECK(host.stats().plugin_gone == 3);
}

void test_a_call_after_the_transport_died_inside_call_reaches_the_sink() {
  FakeTransport transport;
  Host host(HostLimits{}, &transport);
  CHECK(host.handshake(full_manifest()).accepted);
  const std::vector<std::uint8_t> payload = bytes_of({1, 2});

  const CallId first = host.call(RequestType::kAddMesh, payload.data(), 2, 0);
  CHECK(first.valid());
  transport.open = false;
  // The transport refuses the send: the call fails immediately and is delivered on the next poll.
  const CallId second = host.call(RequestType::kAddMesh, payload.data(), 2, 1);
  CHECK(!second.valid());
  CHECK(host.stats().plugin_gone >= 1);
  RecordingSink sink;
  host.poll(2, 1024, &sink);
  CHECK(sink.failures == 1);  // the call that was in flight when the pipe closed
  CHECK(sink.last_failed_call == first);
  CHECK(sink.last_failure == CallOutcome::kPluginGone);
}

void test_a_payload_over_the_limit_is_refused_before_the_wire() {
  FakeTransport transport;
  HostLimits limits;
  limits.max_payload_bytes = 64;
  Host host(limits, &transport);
  CHECK(host.handshake(full_manifest()).accepted);

  std::vector<std::uint8_t> payload(65, 7);
  const CallId refused = host.call(RequestType::kAddMesh, payload.data(), 65, 0);
  CHECK(!refused.valid());
  CHECK(host.stats().too_large == 1);
  CHECK(transport.sent.empty());

  payload.resize(64);
  CHECK(host.call(RequestType::kAddMesh, payload.data(), 64, 0).valid());
  CHECK(transport.sent.size() == kFrameHeaderBytes + 64);
}

// ---------------------------------------------------------------------------------------------
// The stream
// ---------------------------------------------------------------------------------------------

void test_a_partial_frame_waits_for_the_rest() {
  FakeTransport transport;
  Host host(HostLimits{}, &transport);
  CHECK(host.handshake(full_manifest()).accepted);
  const std::vector<std::uint8_t> payload = bytes_of({1});
  const CallId call = host.call(RequestType::kQueryScene, payload.data(), 1, 0);

  FrameHeader header;
  header.type = FrameType::kReply;
  header.id = call.value;
  header.payload_bytes = 4;
  std::uint8_t frame[64]{};
  const std::size_t written =
      encode_frame(header, bytes_of({1, 2, 3, 4}).data(), sizeof(frame), frame);

  // Half a header first: nothing may be decoded, nothing may be lost.
  transport.queue_raw(std::vector<std::uint8_t>(frame, frame + 8));
  RecordingSink sink;
  CHECK(host.poll(1, 1024, &sink) == 0);
  CHECK(sink.replies == 0);
  CHECK(host.outcome(call) == CallOutcome::kPending);

  // Then the rest, split again inside the payload.
  transport.queue_raw(std::vector<std::uint8_t>(frame + 8, frame + written - 1));
  CHECK(host.poll(2, 1024, &sink) == 0);
  transport.queue_raw(std::vector<std::uint8_t>(frame + written - 1, frame + written));
  CHECK(host.poll(3, 1024, &sink) == 1);
  CHECK(sink.replies == 1);
  CHECK(sink.last_payload == bytes_of({1, 2, 3, 4}));
  CHECK(host.stats().malformed_frames == 0);
}

void test_a_malformed_stream_is_counted_and_survived() {
  FakeTransport transport;
  Host host(HostLimits{}, &transport);
  CHECK(host.handshake(full_manifest()).accepted);
  const std::vector<std::uint8_t> payload = bytes_of({1});
  const CallId call = host.call(RequestType::kQueryScene, payload.data(), 1, 0);

  // A frame with a broken magic: the host cannot trust the length that follows it, so it drops what
  // it has and counts. It does not close the connection, and it does not crash.
  std::vector<std::uint8_t> rubbish(kFrameHeaderBytes + 8, 0xAB);
  transport.queue_raw(rubbish);
  RecordingSink sink;
  host.poll(1, 1024, &sink);
  CHECK(host.stats().malformed_frames == 1);
  CHECK(sink.replies == 0);

  // A frame that claims more payload than the host will ever accept is a malformed frame too: a
  // length nobody will honour must not make the host wait for bytes that will never come.
  FrameHeader huge;
  huge.type = FrameType::kReply;
  huge.id = call.value;
  std::uint8_t header_bytes[kFrameHeaderBytes]{};
  CHECK(encode_frame(huge, nullptr, kFrameHeaderBytes, header_bytes) == kFrameHeaderBytes);
  header_bytes[12] = 0xFF;  // 128 KiB, over the 64 KiB default
  header_bytes[13] = 0xFF;
  header_bytes[14] = 0x01;
  header_bytes[15] = 0x00;
  transport.queue_raw(std::vector<std::uint8_t>(header_bytes, header_bytes + kFrameHeaderBytes));
  host.poll(2, 1024, &sink);
  CHECK(host.stats().malformed_frames == 2);

  // The host still works afterwards: the call that was in flight completes.
  transport.queue(FrameType::kReply, call.value, bytes_of({0x42}));
  CHECK(host.poll(3, 1024, &sink) == 1);
  CHECK(host.outcome(call) == CallOutcome::kOk);
}

void test_the_byte_budget_bounds_the_work_of_one_poll() {
  FakeTransport transport;
  Host host(HostLimits{}, &transport);
  CHECK(host.handshake(full_manifest()).accepted);
  const std::vector<std::uint8_t> payload = bytes_of({1});
  const CallId first = host.call(RequestType::kQueryScene, payload.data(), 1, 0);
  const CallId second = host.call(RequestType::kQueryScene, payload.data(), 1, 0);
  CHECK(first.valid() && second.valid());

  transport.queue(FrameType::kReply, first.value, bytes_of({1, 2}));
  transport.queue(FrameType::kReply, second.value, bytes_of({3, 4}));
  RecordingSink sink;
  // Exactly one frame's worth of budget: the second answer must wait for the next poll.
  const std::uint32_t one_frame = kFrameHeaderBytes + 2;
  CHECK(host.poll(1, one_frame, &sink) == 1);
  CHECK(sink.replies == 1);
  CHECK(host.in_flight() == 1);
  CHECK(host.poll(2, one_frame, &sink) == 1);
  CHECK(sink.replies == 2);
  CHECK(host.in_flight() == 0);
}

void test_a_heartbeat_does_not_disturb_a_call() {
  FakeTransport transport;
  Host host(HostLimits{}, &transport);
  CHECK(host.handshake(full_manifest()).accepted);
  const std::vector<std::uint8_t> payload = bytes_of({1});
  const CallId call = host.call(RequestType::kQueryScene, payload.data(), 1, 0);

  transport.queue(FrameType::kHeartbeat, 0, {});
  RecordingSink sink;
  CHECK(host.poll(1, 1024, &sink) == 0);
  CHECK(host.outcome(call) == CallOutcome::kPending);
  CHECK(host.stats().stale_replies == 0);  // a heartbeat is not an answer to anything

  transport.queue(FrameType::kReply, call.value, bytes_of({5}));
  CHECK(host.poll(2, 1024, &sink) == 1);
  CHECK(host.outcome(call) == CallOutcome::kOk);
}

void test_the_same_script_gives_the_same_numbers() {
  const auto run = []() {
    FakeTransport transport;
    HostLimits limits;
    limits.max_in_flight = 2;
    Host host(limits, &transport);
    host.handshake(full_manifest());
    const std::vector<std::uint8_t> payload = bytes_of({1, 2, 3});
    const CallId a = host.call(RequestType::kAddMesh, payload.data(), 3, 0);
    CHECK(host.call(RequestType::kQueryScene, payload.data(), 3, 0).valid());
    host.call(RequestType::kDrawPanel, payload.data(), 3, 0);  // full
    transport.queue(FrameType::kReply, a.value, bytes_of({9}));
    transport.queue(FrameType::kHeartbeat, 0, {});
    transport.queue(FrameType::kReply, 0xDEADBEEF, bytes_of({8}));  // stale
    RecordingSink sink;
    host.poll(1, 1024, &sink);
    host.poll(200, 1024, &sink);  // b times out
    return host.stats();
  };
  const HostStats first = run();
  const HostStats second = run();
  CHECK(first.calls_sent == second.calls_sent);
  CHECK(first.calls_completed == second.calls_completed);
  CHECK(first.timeouts == second.timeouts);
  CHECK(first.stale_replies == second.stale_replies);
  CHECK(first.refused_full == second.refused_full);
  CHECK(first.bytes_in == second.bytes_in);
  CHECK(first.bytes_out == second.bytes_out);
  CHECK(first.calls_sent == 2);
  CHECK(first.calls_completed == 1);
  CHECK(first.timeouts == 1);
  CHECK(first.stale_replies == 1);
  CHECK(first.refused_full == 1);
}

void test_the_constructor_clamps_and_reports_what_it_used() {
  FakeTransport transport;
  HostLimits broken;
  broken.max_in_flight = 0;
  broken.max_payload_bytes = 1;
  broken.call_timeout_ms = 0;
  Host host(broken, &transport);  // the transport is never touched: the host is not usable
  CHECK(host.limits().max_in_flight == 8);
  CHECK(host.limits().max_payload_bytes == 64 * 1024);
  CHECK(host.limits().call_timeout_ms == 100);
  CHECK(!host.ready());
  CHECK(!host.handshake(manifest_with(0, {})).accepted);
  CHECK(host.handshake(manifest_with(0, {})).bad_limits == 1);

  // A host without a transport is a host that cannot call, not a crash.
  Host naked(HostLimits{}, nullptr);
  CHECK(naked.handshake(full_manifest()).accepted);
  const std::vector<std::uint8_t> payload = bytes_of({1});
  CHECK(!naked.call(RequestType::kAddMesh, payload.data(), 1, 0).valid());
  CHECK(naked.stats().plugin_gone == 1);
  RecordingSink sink;
  CHECK(naked.poll(1, 1024, &sink) == 0);
  CHECK(sink.failures == 0);
  CHECK(naked.in_flight() == 0);
}

void test_a_poll_without_a_sink_consumes_nothing() {
  FakeTransport transport;
  Host host(HostLimits{}, &transport);
  CHECK(host.handshake(full_manifest()).accepted);
  const std::vector<std::uint8_t> payload = bytes_of({1});
  const CallId call = host.call(RequestType::kQueryScene, payload.data(), 1, 0);
  transport.queue(FrameType::kReply, call.value, bytes_of({4, 2}));

  CHECK(host.poll(1, 1024, nullptr) == 0);
  CHECK(transport.inbox_position == 0);  // no sink, no reason to read: the answer is not lost
  CHECK(host.outcome(call) == CallOutcome::kPending);

  RecordingSink sink;
  CHECK(host.poll(2, 1024, &sink) == 1);
  CHECK(sink.last_payload == bytes_of({4, 2}));
}

void test_a_reused_slot_gets_a_new_generation() {
  FakeTransport transport;
  HostLimits limits;
  limits.max_in_flight = 1;
  Host host(limits, &transport);
  CHECK(host.handshake(full_manifest()).accepted);
  const std::vector<std::uint8_t> payload = bytes_of({1});
  RecordingSink sink;

  CallId previous{};
  for (std::uint32_t round = 0; round < 4; ++round) {
    const CallId call = host.call(RequestType::kQueryScene, payload.data(), 1, 0);
    CHECK(call.valid());
    CHECK(call.slot() == 0);
    CHECK(call.generation() > previous.generation());  // 24 bits before it can wrap
    transport.queue(FrameType::kReply, call.value, bytes_of({0}));
    CHECK(host.poll(1, 1024, &sink) == 1);
    CHECK(host.outcome(call) == CallOutcome::kOk);
    previous = call;
  }
  CHECK(sink.replies == 4);
}

void test_outcome_names_are_distinct() {
  const CallOutcome outcomes[] = {CallOutcome::kPending, CallOutcome::kOk,   CallOutcome::kError,
                                  CallOutcome::kTimeout, CallOutcome::kPluginGone,
                                  CallOutcome::kRefusedCapability, CallOutcome::kRefusedFull,
                                  CallOutcome::kNotReady, CallOutcome::kTooLarge};
  for (std::size_t a = 0; a < sizeof(outcomes) / sizeof(outcomes[0]); ++a) {
    const char* name = call_outcome_name(outcomes[a]);
    CHECK(name != nullptr && std::strlen(name) > 0);
    for (std::size_t b = a + 1; b < sizeof(outcomes) / sizeof(outcomes[0]); ++b) {
      CHECK(std::strcmp(name, call_outcome_name(outcomes[b])) != 0);
    }
  }
}

// ---------------------------------------------------------------------------------------------
// The manifest on the wire
// ---------------------------------------------------------------------------------------------

void test_a_manifest_is_twelve_bytes_and_no_other_length() {
  PluginManifest manifest;
  manifest.version = ProtocolVersion{1, 2};
  manifest.plugin_id = 0x11223344u;
  manifest.capabilities.add(Capability::kGeometry);
  manifest.capabilities.add(Capability::kSceneRead);
  manifest.capabilities.add(Capability::kUiPanel);

  std::uint8_t buffer[32]{};
  CHECK(encode_manifest(manifest, buffer, sizeof(buffer)) == kManifestBytes);
  CHECK(kManifestBytes == 12);
  // Little-endian, field by field: major, minor, id, mask.
  CHECK(buffer[0] == 1 && buffer[1] == 0);
  CHECK(buffer[2] == 2 && buffer[3] == 0);
  CHECK(buffer[4] == 0x44 && buffer[5] == 0x33 && buffer[6] == 0x22 && buffer[7] == 0x11);
  CHECK(buffer[8] == 0x15 && buffer[9] == 0 && buffer[10] == 0 && buffer[11] == 0);
  std::uint8_t tight[11]{};
  CHECK(encode_manifest(manifest, tight, sizeof(tight)) == 0);
  CHECK(encode_manifest(manifest, nullptr, 32) == 0);

  PluginManifest decoded;
  std::uint32_t unknown = 99;
  CHECK(decode_manifest(buffer, kManifestBytes, &decoded, &unknown) == ManifestVerdict::kOk);
  CHECK(unknown == 0);
  CHECK(decoded.version == (ProtocolVersion{1, 2}));
  CHECK(decoded.plugin_id == 0x11223344u);
  CHECK(decoded.capabilities.count() == 3);
  CHECK(decoded.capabilities.has(Capability::kUiPanel));
  CHECK(!decoded.capabilities.has(Capability::kShading));
}

void test_a_manifest_of_the_wrong_length_is_refused() {
  PluginManifest manifest;
  manifest.plugin_id = 7;
  std::uint8_t buffer[32]{};
  CHECK(encode_manifest(manifest, buffer, sizeof(buffer)) == kManifestBytes);

  PluginManifest decoded;
  CHECK(decode_manifest(buffer, 0, &decoded, nullptr) == ManifestVerdict::kTooShort);
  CHECK(decode_manifest(buffer, 11, &decoded, nullptr) == ManifestVerdict::kTooShort);
  CHECK(decode_manifest(nullptr, 12, &decoded, nullptr) == ManifestVerdict::kTooShort);
  // A longer payload is not "twelve bytes and something else": nobody appends to a fixed record, so
  // the extra bytes are a protocol error and not a hint.
  CHECK(decode_manifest(buffer, 13, &decoded, nullptr) == ManifestVerdict::kTooLong);
}

void test_a_manifest_must_name_a_plugin_and_ask_only_for_known_rights() {
  PluginManifest manifest;
  manifest.version = ProtocolVersion{1, 1};
  manifest.plugin_id = 0;
  std::uint8_t buffer[16]{};
  CHECK(encode_manifest(manifest, buffer, sizeof(buffer)) == kManifestBytes);
  PluginManifest decoded;
  CHECK(decode_manifest(buffer, kManifestBytes, &decoded, nullptr) == ManifestVerdict::kBadPluginId);

  // Bit 7 is a capability this protocol does not know. Asking for it is a refusal, and the host says
  // *which* bit it did not understand instead of granting the rest silently.
  manifest.plugin_id = 9;
  manifest.capabilities.add(Capability::kSceneWrite);
  CHECK(encode_manifest(manifest, buffer, sizeof(buffer)) == kManifestBytes);
  buffer[8] = static_cast<std::uint8_t>(buffer[8] | 0x80);
  std::uint32_t unknown = 0;
  CHECK(decode_manifest(buffer, kManifestBytes, &decoded, &unknown) ==
        ManifestVerdict::kUnknownCapability);
  CHECK(unknown == 0x80u);

  buffer[8] = 0xFF;  // all eight bits, of which the first six are known
  buffer[9] = 0xFF;
  CHECK(decode_manifest(buffer, kManifestBytes, &decoded, &unknown) ==
        ManifestVerdict::kUnknownCapability);
  CHECK(unknown == 0xFFC0u);  // exactly the bits above kCapabilityCount
}

void test_the_host_takes_its_handshake_from_the_bytes_a_plugin_sent() {
  FakeTransport transport;
  Host host(HostLimits{}, &transport);
  PluginManifest manifest;
  manifest.version = ProtocolVersion{1, 2};
  manifest.plugin_id = 0xABCD0001u;
  manifest.capabilities.add(Capability::kGeometry);
  manifest.capabilities.add(Capability::kSceneRead);

  std::uint8_t payload[kManifestBytes]{};
  CHECK(encode_manifest(manifest, payload, sizeof(payload)) == kManifestBytes);
  const HandshakeReport report = host.handshake_from_hello(payload, kManifestBytes);
  CHECK(report.accepted);
  CHECK(report.bad_manifest == 0);
  CHECK(report.agreed == (ProtocolVersion{1, 2}));
  CHECK(host.ready());
  CHECK(host.capabilities().has(Capability::kGeometry));
  CHECK(host.stats().rejected_manifests == 0);

  // And the same host, given rubbish, refuses and counts - and stays unready for every later call.
  FakeTransport other_transport;
  Host other(HostLimits{}, &other_transport);
  std::uint8_t rubbish[kManifestBytes]{};
  rubbish[0] = 1;  // version 1.0, plugin id 0
  const HandshakeReport refused = other.handshake_from_hello(rubbish, kManifestBytes);
  CHECK(!refused.accepted);
  CHECK(refused.bad_manifest == static_cast<std::uint32_t>(ManifestVerdict::kBadPluginId));
  CHECK(!other.ready());
  CHECK(other.stats().rejected_manifests == 1);
  const std::vector<std::uint8_t> request = bytes_of({1});
  CHECK(!other.call(RequestType::kAddMesh, request.data(), 1, 0).valid());
  CHECK(other.stats().not_ready == 1);

  // A truncated hello is the same refusal under a different number.
  FakeTransport third_transport;
  Host third(HostLimits{}, &third_transport);
  CHECK(third.handshake_from_hello(payload, 5).bad_manifest ==
        static_cast<std::uint32_t>(ManifestVerdict::kTooShort));
  CHECK(third.stats().rejected_manifests == 1);
}

void test_the_answer_to_a_manifest_says_why() {
  // Accepted: agreement version and status 0.
  HandshakeReport accepted;
  accepted.accepted = true;
  accepted.agreed = ProtocolVersion{1, 2};
  std::uint8_t buffer[kHandshakeReplyBytes]{};
  CHECK(encode_handshake_reply(accepted, buffer, sizeof(buffer)) == kHandshakeReplyBytes);
  CHECK(encode_handshake_reply(accepted, buffer, 7) == 0);
  CHECK(encode_handshake_reply(accepted, nullptr, 16) == 0);
  CHECK(buffer[0] == 1 && buffer[2] == 2 && buffer[4] == 0 && buffer[6] == 0);

  HandshakeReplyPayload decoded;
  CHECK(decode_handshake_reply(buffer, kHandshakeReplyBytes, &decoded));
  CHECK(decoded.status == HandshakeStatus::kAccepted);
  CHECK(decoded.agreed == (ProtocolVersion{1, 2}));

  // Every refusal keeps its own number, and the agreed version is zero: nothing was agreed.
  HandshakeReport skew;
  skew.version_skew = true;
  CHECK(encode_handshake_reply(skew, buffer, sizeof(buffer)) == kHandshakeReplyBytes);
  CHECK(decode_handshake_reply(buffer, kHandshakeReplyBytes, &decoded));
  CHECK(decoded.status == HandshakeStatus::kVersionSkew);
  CHECK(decoded.agreed == (ProtocolVersion{0, 0}));

  HandshakeReport major;
  major.major_mismatch = true;
  CHECK(encode_handshake_reply(major, buffer, sizeof(buffer)) == kHandshakeReplyBytes);
  CHECK(decode_handshake_reply(buffer, kHandshakeReplyBytes, &decoded));
  CHECK(decoded.status == HandshakeStatus::kMajorMismatch);

  HandshakeReport limits;
  limits.bad_limits = 1;
  CHECK(encode_handshake_reply(limits, buffer, sizeof(buffer)) == kHandshakeReplyBytes);
  CHECK(decode_handshake_reply(buffer, kHandshakeReplyBytes, &decoded));
  CHECK(decoded.status == HandshakeStatus::kBadLimits);

  HandshakeReport manifest;
  manifest.bad_manifest = 3;
  CHECK(encode_handshake_reply(manifest, buffer, sizeof(buffer)) == kHandshakeReplyBytes);
  CHECK(decode_handshake_reply(buffer, kHandshakeReplyBytes, &decoded));
  CHECK(decoded.status == HandshakeStatus::kBadManifest);

  // A reply of the wrong length, or with a status nobody defined, is refused rather than guessed.
  CHECK(!decode_handshake_reply(buffer, 7, &decoded));
  CHECK(!decode_handshake_reply(buffer, 9, &decoded));
  CHECK(!decode_handshake_reply(nullptr, kHandshakeReplyBytes, &decoded));
  buffer[4] = 9;
  CHECK(!decode_handshake_reply(buffer, kHandshakeReplyBytes, &decoded));
}

void run_all() {
  test_a_frame_is_a_header_and_a_payload();
  test_a_short_buffer_is_refused_rather_than_read_past();
  test_a_header_is_checked_before_it_is_believed();
  test_every_request_knows_its_capability();
  test_the_version_is_negotiated_down_and_never_up();
  test_a_refused_handshake_leaves_a_host_that_can_do_nothing();
  test_a_plugin_may_announce_less_than_it_was_granted_but_never_more();
  test_broken_limits_are_reported_at_construction();
  test_a_call_without_its_capability_never_reaches_the_wire();
  test_an_answer_finds_its_call();
  test_a_late_answer_is_not_delivered_to_the_next_caller();
  test_the_table_refuses_instead_of_growing();
  test_a_dead_plugin_fails_its_calls_instead_of_hanging_them();
  test_a_call_after_the_transport_died_inside_call_reaches_the_sink();
  test_a_payload_over_the_limit_is_refused_before_the_wire();
  test_a_partial_frame_waits_for_the_rest();
  test_a_malformed_stream_is_counted_and_survived();
  test_the_byte_budget_bounds_the_work_of_one_poll();
  test_a_heartbeat_does_not_disturb_a_call();
  test_the_same_script_gives_the_same_numbers();
  test_a_manifest_is_twelve_bytes_and_no_other_length();
  test_a_manifest_of_the_wrong_length_is_refused();
  test_a_manifest_must_name_a_plugin_and_ask_only_for_known_rights();
  test_the_host_takes_its_handshake_from_the_bytes_a_plugin_sent();
  test_the_answer_to_a_manifest_says_why();
  test_the_constructor_clamps_and_reports_what_it_used();
  test_a_poll_without_a_sink_consumes_nothing();
  test_a_reused_slot_gets_a_new_generation();
  test_outcome_names_are_distinct();
}

}  // namespace

int main() {
  std::printf("plugin host\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
