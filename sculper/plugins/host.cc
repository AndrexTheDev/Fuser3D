// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "host.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sculper::plugins {
namespace {

constexpr std::uint32_t kMaxSlots = 256;  ///< the id packs the slot into eight bits
constexpr std::uint32_t kMinPayload = 64;
constexpr std::uint32_t kMaxPayload = 4u * 1024u * 1024u;
constexpr std::uint32_t kMaxTimeoutMs = 60000;

void write_u16(std::uint8_t* out, std::uint16_t value) {
  out[0] = static_cast<std::uint8_t>(value & 0xFFu);
  out[1] = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
}

void write_u32(std::uint8_t* out, std::uint32_t value) {
  out[0] = static_cast<std::uint8_t>(value & 0xFFu);
  out[1] = static_cast<std::uint8_t>((value >> 8) & 0xFFu);
  out[2] = static_cast<std::uint8_t>((value >> 16) & 0xFFu);
  out[3] = static_cast<std::uint8_t>((value >> 24) & 0xFFu);
}

std::uint16_t read_u16(const std::uint8_t* in) {
  return static_cast<std::uint16_t>(static_cast<std::uint16_t>(in[0]) |
                                    (static_cast<std::uint16_t>(in[1]) << 8));
}

std::uint32_t read_u32(const std::uint8_t* in) {
  return static_cast<std::uint32_t>(in[0]) | (static_cast<std::uint32_t>(in[1]) << 8) |
         (static_cast<std::uint32_t>(in[2]) << 16) | (static_cast<std::uint32_t>(in[3]) << 24);
}

bool known_frame_type(std::uint16_t value) {
  return value >= static_cast<std::uint16_t>(FrameType::kHello) &&
         value <= static_cast<std::uint16_t>(FrameType::kHeartbeat);
}

}  // namespace

std::size_t encode_frame(const FrameHeader& header, const std::uint8_t* payload,
                         std::size_t capacity, std::uint8_t* out) {
  if (out == nullptr) return 0;
  const std::size_t total = static_cast<std::size_t>(kFrameHeaderBytes) + header.payload_bytes;
  if (capacity < total) return 0;
  if (header.payload_bytes > 0 && payload == nullptr) return 0;

  write_u32(out + 0, header.magic);
  write_u16(out + 4, static_cast<std::uint16_t>(header.type));
  write_u16(out + 6, header.flags);
  write_u32(out + 8, header.id);
  write_u32(out + 12, header.payload_bytes);
  for (std::uint32_t index = 0; index < header.payload_bytes; ++index) {
    out[kFrameHeaderBytes + index] = payload[index];
  }
  return total;
}

bool decode_header(const std::uint8_t* in, std::size_t bytes, FrameHeader* header) {
  if (in == nullptr || header == nullptr) return false;
  if (bytes < kFrameHeaderBytes) return false;
  header->magic = read_u32(in + 0);
  header->type = static_cast<FrameType>(read_u16(in + 4));
  header->flags = read_u16(in + 6);
  header->id = read_u32(in + 8);
  header->payload_bytes = read_u32(in + 12);
  return true;
}

FrameVerdict check_frame(const FrameHeader& header, std::uint32_t max_payload) {
  if (header.magic != kProtocolMagic) return FrameVerdict::kBadMagic;
  if (!known_frame_type(static_cast<std::uint16_t>(header.type))) return FrameVerdict::kUnknownType;
  if (header.payload_bytes > max_payload) return FrameVerdict::kTooLarge;
  return FrameVerdict::kOk;
}

Capability required_capability(RequestType type) {
  switch (type) {
    case RequestType::kAddMesh:
      return Capability::kGeometry;
    case RequestType::kEvaluateMaterial:
      return Capability::kShading;
    case RequestType::kQueryScene:
      return Capability::kSceneRead;
    case RequestType::kModifyScene:
      return Capability::kSceneWrite;
    case RequestType::kDrawPanel:
      return Capability::kUiPanel;
  }
  // An unknown request type is not a capability anyone can hold; the caller compares it against the
  // declared set and is refused, which is the safe answer for a protocol that grew a case this host
  // does not know.
  return Capability::kNetwork;
}

namespace {

struct NamedCapability {
  const char* name;
  Capability capability;
};

/// The one table. Six entries, in protocol order, one per bit.
constexpr NamedCapability kCapabilityNames[] = {
    {"geometry", Capability::kGeometry},
    {"shading", Capability::kShading},
    {"scene-read", Capability::kSceneRead},
    {"scene-write", Capability::kSceneWrite},
    {"ui-panel", Capability::kUiPanel},
    {"network", Capability::kNetwork},
};

}  // namespace

const char* capability_name(Capability capability) {
  for (const NamedCapability& entry : kCapabilityNames) {
    if (entry.capability == capability) return entry.name;
  }
  // No capability has no name; "unknown" is the honest answer for a value from outside this build.
  return "unknown";
}

bool capability_from_name(std::string_view name, Capability* out) {
  for (const NamedCapability& entry : kCapabilityNames) {
    if (name == entry.name) {
      if (out != nullptr) *out = entry.capability;
      return true;
    }
  }
  return false;
}

std::vector<std::string> capability_names() {
  std::vector<std::string> names;
  for (const NamedCapability& entry : kCapabilityNames) names.emplace_back(entry.name);
  return names;
}

std::size_t encode_manifest(const PluginManifest& manifest, std::uint8_t* out,
                            std::size_t capacity) {
  if (out == nullptr || capacity < kManifestBytes) return 0;
  write_u16(out + 0, manifest.version.major);
  write_u16(out + 2, manifest.version.minor);
  write_u32(out + 4, manifest.plugin_id);
  write_u32(out + 8, manifest.capabilities.mask());
  return kManifestBytes;
}

ManifestVerdict decode_manifest(const std::uint8_t* in, std::size_t bytes, PluginManifest* out,
                                std::uint32_t* unknown_bits) {
  if (unknown_bits != nullptr) *unknown_bits = 0;
  if (in == nullptr || out == nullptr) return ManifestVerdict::kTooShort;
  if (bytes < kManifestBytes) return ManifestVerdict::kTooShort;
  if (bytes > kManifestBytes) return ManifestVerdict::kTooLong;

  PluginManifest decoded;
  decoded.version = ProtocolVersion{read_u16(in + 0), read_u16(in + 2)};
  decoded.plugin_id = read_u32(in + 4);
  const std::uint32_t mask = read_u32(in + 8);

  if (decoded.plugin_id == 0) return ManifestVerdict::kBadPluginId;
  const std::uint32_t known = (1u << kCapabilityCount) - 1u;
  if ((mask & ~known) != 0) {
    // Not "grant what we understand and ignore the rest": a plugin that asked for a right this host
    // cannot check must not run under the illusion that it got it.
    if (unknown_bits != nullptr) *unknown_bits = mask & ~known;
    return ManifestVerdict::kUnknownCapability;
  }
  for (std::uint32_t bit = 0; bit < kCapabilityCount; ++bit) {
    if ((mask & (1u << bit)) != 0) decoded.capabilities.add(static_cast<Capability>(bit));
  }
  *out = decoded;
  return ManifestVerdict::kOk;
}

std::size_t encode_handshake_reply(const HandshakeReport& report, std::uint8_t* out,
                                   std::size_t capacity) {
  if (out == nullptr || capacity < kHandshakeReplyBytes) return 0;
  HandshakeStatus status = HandshakeStatus::kAccepted;
  if (!report.accepted) {
    if (report.bad_limits != 0) {
      status = HandshakeStatus::kBadLimits;
    } else if (report.bad_manifest != 0) {
      status = HandshakeStatus::kBadManifest;
    } else if (report.major_mismatch) {
      status = HandshakeStatus::kMajorMismatch;
    } else {
      status = HandshakeStatus::kVersionSkew;
    }
  }
  const ProtocolVersion agreed = report.accepted ? report.agreed : ProtocolVersion{0, 0};
  write_u16(out + 0, agreed.major);
  write_u16(out + 2, agreed.minor);
  write_u16(out + 4, static_cast<std::uint16_t>(status));
  write_u16(out + 6, 0);
  return kHandshakeReplyBytes;
}

bool decode_handshake_reply(const std::uint8_t* in, std::size_t bytes,
                            HandshakeReplyPayload* out) {
  if (in == nullptr || out == nullptr || bytes != kHandshakeReplyBytes) return false;
  const std::uint16_t status = read_u16(in + 4);
  if (status > static_cast<std::uint16_t>(HandshakeStatus::kBadManifest)) return false;
  out->agreed = ProtocolVersion{read_u16(in + 0), read_u16(in + 2)};
  out->status = static_cast<HandshakeStatus>(status);
  return true;
}

const char* call_outcome_name(CallOutcome outcome) {
  switch (outcome) {
    case CallOutcome::kPending:
      return "pending";
    case CallOutcome::kOk:
      return "ok";
    case CallOutcome::kError:
      return "error";
    case CallOutcome::kTimeout:
      return "timeout";
    case CallOutcome::kPluginGone:
      return "plugin-gone";
    case CallOutcome::kRefusedCapability:
      return "refused-capability";
    case CallOutcome::kRefusedFull:
      return "refused-full";
    case CallOutcome::kNotReady:
      return "not-ready";
    case CallOutcome::kTooLarge:
      return "too-large";
  }
  return "unknown";
}

Host::Host(const HostLimits& limits, Transport* transport) : transport_(transport) {
  HostLimits clamped = limits;
  bool valid = true;
  if (clamped.max_in_flight < 1 || clamped.max_in_flight > kMaxSlots) {
    clamped.max_in_flight = 8;
    valid = false;
  }
  if (clamped.max_payload_bytes < kMinPayload || clamped.max_payload_bytes > kMaxPayload) {
    clamped.max_payload_bytes = 64 * 1024;
    valid = false;
  }
  if (clamped.call_timeout_ms < 1 || clamped.call_timeout_ms > kMaxTimeoutMs) {
    clamped.call_timeout_ms = 100;
    valid = false;
  }
  if (clamped.version.major != kHostProtocol.major || clamped.version.minor > kHostProtocol.minor) {
    clamped.version = kHostProtocol;
    valid = false;
  }
  limits_ = clamped;
  handshake_.bad_limits = valid ? 0u : 1u;
  ready_ = false;

  slots_.resize(clamped.max_in_flight);
  for (Slot& slot : slots_) slot = Slot{};
  send_buffer_.resize(static_cast<std::size_t>(kFrameHeaderBytes) + clamped.max_payload_bytes);
  receive_buffer_.resize(static_cast<std::size_t>(kFrameHeaderBytes) + clamped.max_payload_bytes);
}

HandshakeReport Host::handshake(const PluginManifest& manifest) {
  HandshakeReport report;
  if (handshake_.bad_limits != 0) {
    report.bad_limits = 1;
    handshake_ = report;
    ready_ = false;
    return report;
  }
  if (manifest.version.major != limits_.version.major ||
      manifest.version.major != kHostProtocol.major) {
    report.major_mismatch = 1;
    handshake_ = report;
    ready_ = false;
    return report;
  }
  if (manifest.version.minor < kOldestProtocol.minor ||
      manifest.version.minor > limits_.version.minor) {
    // Never negotiate upwards: a plugin that speaks 1.4 and gets "1.3" would find out about the
    // missing feature at the worst possible moment.
    report.version_skew = 1;
    handshake_ = report;
    ready_ = false;
    return report;
  }
  // The plugin is not the authority on what it may do. A manifest that announces more than the caller
  // granted - a descriptor promising "read the scene" and a plugin claiming "write the scene" too -
  // would otherwise end up with a host that forwards exactly those requests, because the capability
  // mask decides which request types are allowed. The plan is the permission; the announcement is a
  // claim, and a claim outside the permission is a refusal, not a negotiation.
  if (check_granted_) {
    const CapabilitySet extra = manifest.capabilities.without(granted_);
    if (extra.count() != 0) {
      ++stats_.capability_escalations;
      report.unrequested_capabilities = extra.count();
      handshake_ = report;
      ready_ = false;
      return report;
    }
  }
  report.accepted = true;
  report.agreed = ProtocolVersion{limits_.version.major, manifest.version.minor};
  handshake_ = report;
  capabilities_ = manifest.capabilities;
  ready_ = true;
  return report;
}

HandshakeReport Host::handshake_from_hello(const std::uint8_t* payload, std::uint32_t bytes) {
  PluginManifest manifest;
  std::uint32_t unknown_bits = 0;
  const ManifestVerdict verdict = decode_manifest(payload, bytes, &manifest, &unknown_bits);
  if (verdict != ManifestVerdict::kOk) {
    ++stats_.rejected_manifests;
    HandshakeReport report;
    report.bad_manifest = static_cast<std::uint32_t>(verdict);  // the verdict *is* the reason
    handshake_ = report;
    ready_ = false;
    return report;
  }
  return handshake(manifest);
}

CallOutcome Host::outcome(CallId call) const {
  if (!call.valid()) return CallOutcome::kPending;
  const std::uint32_t index = call.slot();
  if (index >= slots_.size()) return CallOutcome::kPending;
  const Slot& slot = slots_[index];
  if (slot.call != call) return CallOutcome::kPending;  // a reused slot: this id is not that call
  return slot.outcome;
}

void Host::finish(std::uint32_t index, CallOutcome outcome, const std::uint8_t* payload,
                  std::uint32_t bytes, ReplySink* sink) {
  Slot& slot = slots_[index];
  if (!slot.live) return;
  slot.live = false;
  slot.outcome = outcome;
  if (in_flight_ > 0) --in_flight_;
  switch (outcome) {
    case CallOutcome::kOk:
    case CallOutcome::kError:
      ++stats_.calls_completed;
      break;
    case CallOutcome::kTimeout:
      ++stats_.timeouts;
      break;
    case CallOutcome::kPluginGone:
      ++stats_.plugin_gone;
      break;
    default:
      break;
  }
  if (sink == nullptr) {
    // Finished without anyone to tell: `abandon` is the only producer of this state, and its calls
    // are failures, which is why the flush in `poll` only ever reports `on_failure`.
    slot.undelivered = true;
    return;
  }
  if (outcome == CallOutcome::kOk || outcome == CallOutcome::kError) {
    sink->on_reply(slot.call, payload, bytes);
  } else {
    sink->on_failure(slot.call, outcome);
  }
}

std::uint32_t Host::abandon() {
  std::uint32_t failed = 0;
  for (std::uint32_t index = 0; index < slots_.size(); ++index) {
    if (slots_[index].live) {
      finish(index, CallOutcome::kPluginGone, nullptr, 0, nullptr);
      ++failed;
    }
  }
  return failed;
}

CallId Host::call(RequestType type, const std::uint8_t* payload, std::uint32_t bytes,
                  std::uint64_t now_ms) {
  if (!ready_) {
    ++stats_.not_ready;
    return CallId{};
  }
  if (!capabilities_.has(required_capability(type))) {
    ++stats_.refused_capability;
    return CallId{};
  }
  if (bytes > limits_.max_payload_bytes) {
    ++stats_.too_large;
    return CallId{};
  }
  if (transport_ == nullptr || !transport_->alive()) {
    // The pipe is closed. Every call that was in flight is already lost; say so now rather than let
    // the caller wait for a timeout that will not come.
    ++stats_.plugin_gone;
    abandon();
    return CallId{};
  }

  // A free slot, round-robin from the last one allocated: the cheapest way to keep a hot call from
  // always landing in slot zero and stretching the reuse pattern to its limit.
  std::uint32_t index = kMaxSlots;
  for (std::uint32_t probe = 0; probe < slots_.size(); ++probe) {
    const std::uint32_t candidate = (next_slot_ + probe) % static_cast<std::uint32_t>(slots_.size());
    if (!slots_[candidate].live) {
      index = candidate;
      break;
    }
  }
  if (index == kMaxSlots) {
    ++stats_.refused_full;
    return CallId{};
  }

  Slot& slot = slots_[index];
  slot.generation = (slot.generation + 1u) & 0x00FFFFFFu;
  if (slot.generation == 0) slot.generation = 1;  // 0 would make the id look like "no call"
  slot.call = CallId{(slot.generation << 8) | index};
  slot.deadline_ms = now_ms + limits_.call_timeout_ms;
  slot.outcome = CallOutcome::kPending;
  slot.live = true;
  slot.undelivered = false;

  FrameHeader header;
  header.type = FrameType::kCall;
  header.id = slot.call.value;
  header.payload_bytes = bytes;
  const std::size_t written =
      encode_frame(header, payload, send_buffer_.size(), send_buffer_.data());
  if (written == 0) {
    // Only reachable if the buffers disagree with the limits, which the constructor prevents.
    slot.live = false;
    ++stats_.too_large;
    return CallId{};
  }
  if (!transport_->send(send_buffer_.data(), static_cast<std::uint32_t>(written))) {
    slot.live = false;
    ++stats_.plugin_gone;
    abandon();
    return CallId{};
  }

  next_slot_ = (index + 1) % static_cast<std::uint32_t>(slots_.size());
  ++in_flight_;
  stats_.max_in_flight_seen = std::max(stats_.max_in_flight_seen, in_flight_);
  ++stats_.calls_sent;
  stats_.bytes_out += written;
  return slot.call;
}

bool Host::send_heartbeat() {
  if (transport_ == nullptr || !transport_->alive()) return false;
  FrameHeader header;
  header.type = FrameType::kHeartbeat;
  header.id = 0;
  header.payload_bytes = 0;
  std::uint8_t frame[kFrameHeaderBytes]{};
  if (encode_frame(header, nullptr, sizeof(frame), frame) != kFrameHeaderBytes) return false;
  if (!transport_->send(frame, kFrameHeaderBytes)) return false;
  stats_.bytes_out += kFrameHeaderBytes;
  return true;
}

std::uint32_t Host::poll(std::uint64_t now_ms, std::uint32_t byte_budget, ReplySink* sink) {
  if (sink == nullptr) return 0;
  std::uint32_t finished = 0;

  // 1. Calls that already failed without a sink (the transport died inside `call`).
  for (Slot& slot : slots_) {
    if (!slot.undelivered) continue;
    slot.undelivered = false;
    sink->on_failure(slot.call, slot.outcome);
    ++finished;
  }

  // 2. Read what the transport has, one frame at a time. A partial frame stays in the buffer: a pipe
  //    delivers what it delivers, and a header split across two reads is normal, not an error.
  std::uint32_t budget = byte_budget;
  while (transport_ != nullptr && budget > 0) {
    const std::size_t room = receive_buffer_.size() - receive_fill_;
    if (room == 0) break;
    const std::uint32_t want = static_cast<std::uint32_t>(std::min<std::size_t>(room, budget));
    const std::uint32_t got = transport_->receive(receive_buffer_.data() + receive_fill_, want);
    if (got == 0) break;
    receive_fill_ += got;
    stats_.bytes_in += got;
    budget -= std::min(budget, got);

    std::size_t consumed = 0;
    while (receive_fill_ - consumed >= kFrameHeaderBytes) {
      FrameHeader header;
      if (!decode_header(receive_buffer_.data() + consumed, receive_fill_ - consumed, &header)) {
        break;
      }
      const FrameVerdict verdict = check_frame(header, limits_.max_payload_bytes);
      if (verdict != FrameVerdict::kOk) {
        // A stream that lost its framing cannot be resynchronised: the length field is what every
        // later byte is parsed against. Drop what is buffered, count it, keep the connection.
        ++stats_.malformed_frames;
        receive_fill_ = 0;
        consumed = 0;
        break;
      }
      const std::size_t total = static_cast<std::size_t>(kFrameHeaderBytes) + header.payload_bytes;
      if (receive_fill_ - consumed < total) break;  // the rest is still in the pipe
      const std::uint8_t* body = receive_buffer_.data() + consumed + kFrameHeaderBytes;

      // The frame is complete and was accepted: this is the moment the plugin proved it is talking.
      last_frame_ms_ = now_ms;
      if (header.type == FrameType::kReply || header.type == FrameType::kError) {
        const std::uint32_t index = header.id & 0xFFu;
        const bool matches = index < slots_.size() && slots_[index].live &&
                             slots_[index].call.value == header.id;
        if (!matches) {
          // An answer to a call that already timed out, or an id nobody issued. Handing it to the
          // slot would give one caller another caller's result.
          ++stats_.stale_replies;
        } else {
          finish(index, header.type == FrameType::kReply ? CallOutcome::kOk : CallOutcome::kError,
                 body, header.payload_bytes, sink);
          ++finished;
        }
      }
      consumed += total;
    }
    if (consumed > 0) {
      if (consumed < receive_fill_) {
        std::move(receive_buffer_.begin() + static_cast<std::ptrdiff_t>(consumed),
                  receive_buffer_.begin() + static_cast<std::ptrdiff_t>(receive_fill_),
                  receive_buffer_.begin());
      }
      receive_fill_ -= static_cast<std::uint32_t>(consumed);
    }
  }

  // 3. A dead plugin. Every call it still owed fails here, because a call that waits for a pipe that
  //    no longer exists waits forever. This comes *after* the read: a plugin that answered and then
  //    exited has left its answer in the pipe, and dropping the call before reading it would lose a
  //    result the plugin did produce.
  if (transport_ != nullptr && !transport_->alive()) {
    abandon();
    for (Slot& slot : slots_) {
      if (!slot.undelivered) continue;
      slot.undelivered = false;
      sink->on_failure(slot.call, slot.outcome);
      ++finished;
    }
  }

  // 4. Timeouts. The clock is the caller's, so "the call timed out at 101 ms" is a fact and not a
  //    race against a loaded machine.
  for (std::uint32_t index = 0; index < slots_.size(); ++index) {
    if (!slots_[index].live) continue;
    if (now_ms < slots_[index].deadline_ms) continue;
    finish(index, CallOutcome::kTimeout, nullptr, 0, sink);
    ++finished;
  }
  return finished;
}

}  // namespace sculper::plugins
