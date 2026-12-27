// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The plugin host: a protocol, a call table, and the rules a third-party extension lives under.
//
// The first piece of M7's plugin story. The process boundary itself is the *second* piece (it needs a
// real child process and a real pipe); everything on this side of it is arithmetic over bytes, and
// it is where the decisions that keep a crashed plugin from taking the application with it live.
//
// Six decisions:
//
//  * **Frames, not calls.** Every message is a 16-byte header (magic, type, flags, id, payload
//    length) followed by a payload, little-endian, with a hard length limit. A transport that
//    delivers half a header is a transport that will deliver half a header on some machine, so the
//    decoder takes a byte count and refuses rather than reading past it. Every refusal is counted:
//    `malformed_frames` is the number a support ticket is answered with.
//
//  * **The version is negotiated down, never up.** The host speaks 1.0 to 1.3. A plugin that asks
//    for 1.2 gets 1.2; one that asks for 1.4 is refused with `kVersionSkew` instead of being given
//    1.3 and discovering the missing feature three calls later. The agreed version is what the
//    plugin must speak, and the host will not silently understand more than it promised.
//
//  * **Capabilities are checked before the bytes leave.** A plugin declares what it may do at
//    handshake; the mapping from request type to required capability lives in exactly one function.
//    A call that needs a capability the plugin did not declare is refused *without a send* - the
//    cheapest possible refusal, and the only one that cannot be a security bug later.
//
//  * **A call id is never reused.** The id packs a slot and a generation (`generation << 8 | slot`),
//    so a reply to a call that already timed out is recognised as stale instead of being handed to
//    the next caller of the same slot - the bug that makes a plugin system deliver one object's
//    result to another object. The generation is 24 bits: 16 million reuses per slot before an id
//    could repeat, and `stale_replies` counts every late answer that was thrown away.
//
//  * **Time is the caller's, not the clock's.** `poll` takes `now_ms` and decides timeouts itself;
//    the host never reads a clock. That is what makes "the call timed out at 101 ms" a test and not
//    a flaky assertion on a loaded CI machine.
//
//  * **Nothing in a call allocates.** The in-flight table, the send buffer and the receive buffer
//    are sized in the constructor from `HostLimits`. A full table refuses with `kRefusedFull` rather
//    than growing, because a plugin that can make the host allocate is a plugin that can make the
//    host allocate on the frame path - and the exit criterion of M7 is a cost per call, which a
//    malloc would dominate.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sculper::plugins {

/// "SCLP" in little-endian order, as the first four bytes of every frame (0x53, 0x43, 0x4C, 0x50).
inline constexpr std::uint32_t kProtocolMagic = 0x504C4353u;

/// A frame header is exactly this many bytes: magic (4), type (2), flags (2), id (4), length (4).
inline constexpr std::uint32_t kFrameHeaderBytes = 16;

struct ProtocolVersion {
  std::uint16_t major = 1;
  std::uint16_t minor = 0;

  bool operator==(const ProtocolVersion& other) const {
    return major == other.major && minor == other.minor;
  }
  bool operator!=(const ProtocolVersion& other) const { return !(*this == other); }
};

/// The newest protocol the host speaks, and the oldest it still accepts.
inline constexpr ProtocolVersion kHostProtocol{1, 3};
inline constexpr ProtocolVersion kOldestProtocol{1, 0};

enum class FrameType : std::uint16_t {
  kHello = 1,       ///< plugin -> host: protocol version, capabilities
  kHelloReply = 2,  ///< host -> plugin: the agreed version, or a refusal
  kCall = 3,        ///< host -> plugin: one request, payload is the request body
  kReply = 4,       ///< plugin -> host: the answer to that request id
  kError = 5,       ///< either direction: a payload that says what went wrong
  kHeartbeat = 6,   ///< either direction: "still here", keeps the liveness picture current
};

struct FrameHeader {
  std::uint32_t magic = kProtocolMagic;
  FrameType type = FrameType::kHello;
  std::uint16_t flags = 0;
  std::uint32_t id = 0;            ///< request id, 0 for connection-level frames
  std::uint32_t payload_bytes = 0;
};

/// What a frame header is worth. Separate from the decoder, because the encoder must be able to
/// write a frame that the checker would refuse: that is how a malformed stream is tested.
enum class FrameVerdict : std::uint8_t {
  kOk = 0,
  kBadMagic,
  kUnknownType,
  kTooLarge,
};

/// Encodes header and payload into `out`. Returns the bytes written, or 0 when `capacity` is too
/// small - the caller counts that, because a truncated frame is a protocol violation, not a retry.
std::size_t encode_frame(const FrameHeader& header, const std::uint8_t* payload,
                         std::size_t capacity, std::uint8_t* out);

/// Decodes a header from `bytes`. Refuses a buffer shorter than a header rather than reading the
/// next field off the end of what the transport delivered.
bool decode_header(const std::uint8_t* in, std::size_t bytes, FrameHeader* header);

/// Checks a decoded header against the protocol. `max_payload` comes from the host's limits.
FrameVerdict check_frame(const FrameHeader& header, std::uint32_t max_payload);

/// What a plugin may do. Declared at handshake, checked before every call.
enum class Capability : std::uint8_t {
  kGeometry = 0,   ///< add meshes and modify vertex data
  kShading = 1,    ///< register materials and shaders
  kSceneRead = 2,  ///< read objects, transforms and scene settings
  kSceneWrite = 3, ///< change the scene: objects, transforms, settings
  kUiPanel = 4,    ///< draw into its own panel
  kNetwork = 5,    ///< open sockets; refused by default and never granted silently
};

inline constexpr std::uint32_t kCapabilityCount = 6;

/// The capability set a plugin declared. A bitmask, for the same reason the texture slots are one.
class CapabilitySet {
 public:
  bool has(Capability capability) const {
    const auto bit = static_cast<std::uint32_t>(capability);
    if (bit >= kCapabilityCount) return false;
    return (mask_ & (1u << bit)) != 0;
  }
  bool add(Capability capability) {
    const auto bit = static_cast<std::uint32_t>(capability);
    if (bit >= kCapabilityCount) return false;
    if ((mask_ & (1u << bit)) != 0) return false;
    mask_ |= 1u << bit;
    return true;
  }
  /// The capabilities in this set that `allowed` does not contain. Empty means "nothing extra", and
  /// that is the whole rule a handshake needs: a plugin may announce less than it was granted, never
  /// more.
  CapabilitySet without(const CapabilitySet& allowed) const {
    CapabilitySet result;
    result.mask_ = mask_ & ~allowed.mask_;
    return result;
  }
  bool operator==(const CapabilitySet& other) const { return mask_ == other.mask_; }
  bool operator!=(const CapabilitySet& other) const { return mask_ != other.mask_; }
  std::uint32_t mask() const { return mask_; }
  std::uint32_t count() const {
    std::uint32_t total = 0;
    for (std::uint32_t bit = 0; bit < kCapabilityCount; ++bit) {
      if ((mask_ & (1u << bit)) != 0) ++total;
    }
    return total;
  }

 private:
  std::uint32_t mask_ = 0;
};

/// The protocol's words for the capabilities, and the one mapping to and from them.
///
/// The protocol carries a bitmask, so the *names* never travel: they exist in the handshake's prose,
/// in a plugin's descriptor file, in the command line and in every log line that says which right a
/// plugin asked for. Four places that must agree, so they read one table.
const char* capability_name(Capability capability);

/// Parses a capability name. Returns false for anything that is not one of the six - a caller that
/// treated an unknown name as "no capability" would check a plugin against a smaller permission than
/// its author declared, which is the wrong kind of pass.
bool capability_from_name(std::string_view name, Capability* out);

/// All six names, in protocol order.
std::vector<std::string> capability_names();

/// The request types this protocol version knows, and what each of them requires.
enum class RequestType : std::uint16_t {
  kAddMesh = 1,
  kEvaluateMaterial = 2,
  kQueryScene = 3,
  kModifyScene = 4,
  kDrawPanel = 5,
};

/// The one place the mapping from request to capability lives.
Capability required_capability(RequestType type);

struct PluginManifest {
  ProtocolVersion version{1, 0};
  CapabilitySet capabilities{};
  std::uint32_t plugin_id = 0;  ///< never 0 in a real handshake; the host does not care what it is
};

struct HandshakeReport;  // defined below; the reply encoder only needs the name

/// The HELLO payload: major (u16), minor (u16), plugin id (u32), capability mask (u32) - twelve
/// bytes, little-endian. A fixed record, so a length that is not twelve is a refusal and not the
/// beginning of something the host has to guess the end of.
inline constexpr std::uint32_t kManifestBytes = 12;

/// What a manifest payload was worth. The unknown bits are reported so a plugin built for a newer
/// protocol can be told *which* right it asked for and did not get.
enum class ManifestVerdict : std::uint8_t {
  kOk = 0,
  kTooShort,          ///< fewer than twelve bytes
  kTooLong,           ///< more than twelve: nobody appends to a fixed record
  kBadPluginId,       ///< id 0 is "no plugin", and a refusal is honest
  kUnknownCapability, ///< a bit this protocol version does not know
};

std::size_t encode_manifest(const PluginManifest& manifest, std::uint8_t* out,
                            std::size_t capacity);

/// Decodes a manifest payload. `unknown_bits` receives the capability bits the host does not know
/// (0 when the verdict is kOk); it may be null.
ManifestVerdict decode_manifest(const std::uint8_t* in, std::size_t bytes, PluginManifest* out,
                                std::uint32_t* unknown_bits);

/// The HELLO_REPLY payload: agreed major (u16), agreed minor (u16), status (u16), reserved (u16).
inline constexpr std::uint32_t kHandshakeReplyBytes = 8;

/// Why a handshake ended, as a number the plugin can read. Kept separate from the host's own report
/// because the plugin never sees the report, only these bytes.
enum class HandshakeStatus : std::uint16_t {
  kAccepted = 0,
  kVersionSkew = 1,
  kMajorMismatch = 2,
  kBadLimits = 3,
  kBadManifest = 4,
};

struct HandshakeReplyPayload {
  ProtocolVersion agreed{};
  HandshakeStatus status = HandshakeStatus::kAccepted;
};

/// Encodes the answer to a manifest. A refused handshake says why; the agreed version is zero then.
std::size_t encode_handshake_reply(const HandshakeReport& report, std::uint8_t* out,
                                   std::size_t capacity);

/// Decodes a HELLO_REPLY payload. Requires exactly eight bytes.
bool decode_handshake_reply(const std::uint8_t* in, std::size_t bytes,
                            HandshakeReplyPayload* out);

struct HostLimits {
  std::uint32_t max_in_flight = 8;                  ///< 1 .. 256
  std::uint32_t max_payload_bytes = 64 * 1024;      ///< 64 .. 4 MiB
  std::uint32_t call_timeout_ms = 100;              ///< 1 .. 60000
  ProtocolVersion version = kHostProtocol;          ///< the newest the host speaks (clamped)
};

/// What became of a call. `kPending` until the reply, the timeout or the plugin's death decides it.
enum class CallOutcome : std::uint8_t {
  kPending = 0,
  kOk,
  kError,
  kTimeout,
  kPluginGone,
  kRefusedCapability,
  kRefusedFull,
  kNotReady,
  kTooLarge,
};

const char* call_outcome_name(CallOutcome outcome);

/// A call handle: slot in the low 8 bits, generation above it. Zero is "no call".
struct CallId {
  std::uint32_t value = 0;

  bool valid() const { return value != 0; }
  std::uint32_t slot() const { return value & 0xFFu; }
  std::uint32_t generation() const { return value >> 8; }

  bool operator==(const CallId& other) const { return value == other.value; }
  bool operator!=(const CallId& other) const { return value != other.value; }
};

/// Everything the host counted. Every counter is a thing that did *not* pass silently.
struct HostStats {
  std::uint32_t calls_sent = 0;
  std::uint32_t calls_completed = 0;  ///< replies that arrived for a live call
  std::uint32_t timeouts = 0;
  std::uint32_t refused_capability = 0;
  std::uint32_t refused_full = 0;
  std::uint32_t not_ready = 0;
  std::uint32_t too_large = 0;
  std::uint32_t stale_replies = 0;    ///< answers to ids that are no longer live
  std::uint32_t rejected_manifests = 0; ///< HELLO payloads that did not decode
  std::uint32_t capability_escalations = 0; ///< HELLOs that announced more than the caller granted
  std::uint32_t malformed_frames = 0;
  std::uint32_t plugin_gone = 0;      ///< calls failed because the transport died
  std::uint64_t bytes_out = 0;
  std::uint64_t bytes_in = 0;
  std::uint32_t max_in_flight_seen = 0;
};

/// What a handshake decided.
struct HandshakeReport {
  bool accepted = false;
  ProtocolVersion agreed{};
  bool version_skew = false;     ///< the plugin asked for a protocol the host does not speak
  bool major_mismatch = false;   ///< a different major version is not negotiable at all
  std::uint32_t bad_limits = 0;  ///< the host's own limits were out of range
  /// The HELLO payload did not decode, so nothing was negotiated. The value is the `ManifestVerdict`
  /// as a number, which is how a plugin learns *which* part of its manifest was refused.
  std::uint32_t bad_manifest = 0;
  /// The plugin announced capabilities the caller never granted. The value is how many, so the
  /// sentence can say "two" instead of "some". A plugin that declares its own rights is not a plugin
  /// with a version problem; it is the one case where the *plugin* decides what the host may do for
  /// it, and it is refused before a single call can be made.
  std::uint32_t unrequested_capabilities = 0;
};

/// The byte pipe to a plugin process. The host never blocks on it: `receive` returns what is there,
/// `send` returns whether it took the bytes, `alive` asks the operating system. A test implements
/// this with two arrays; the real bridge implements it with a pipe or a socket.
class Transport {
 public:
  virtual ~Transport() = default;

  /// Reads up to `capacity` bytes. Returns the count, 0 when nothing is available.
  virtual std::uint32_t receive(std::uint8_t* out, std::uint32_t capacity) = 0;
  /// Sends exactly `count` bytes. Returns false when the pipe is closed or full.
  virtual bool send(const std::uint8_t* bytes, std::uint32_t count) = 0;
  /// Whether the far side is still there. The host asks before every call.
  virtual bool alive() const = 0;
};

/// Told about every call that finished. The sink is how a payload leaves the host without the host
/// having to keep a copy: no allocation, no truncation, no ownership question.
class ReplySink {
 public:
  virtual ~ReplySink() = default;

  virtual void on_reply(CallId call, const std::uint8_t* payload, std::uint32_t bytes) = 0;
  virtual void on_failure(CallId call, CallOutcome reason) = 0;
};

class Host {
 public:
  Host(const HostLimits& limits, Transport* transport);

  /// Negotiates the protocol and remembers the plugin's capabilities. A refused handshake leaves the
  /// host unready: every later call is refused with `kNotReady` and counted, because a plugin that
  /// was never accepted must not be able to do anything.
  /// What the caller granted this plugin - for a launched plugin, its plan. A manifest that announces
  /// capabilities outside this set is refused in `handshake` with `unrequested_capabilities` set.
  /// Without this call nothing is checked, which is what the tests and the earlier call paths rely
  /// on; every path that has a plan is expected to set it, because a plugin is not the authority on
  /// what it may do.
  void require_capabilities(const CapabilitySet& granted) {
    granted_ = granted;
    check_granted_ = true;
  }

  HandshakeReport handshake(const PluginManifest& manifest);

  /// The same handshake, from the bytes a plugin actually sent: decodes the HELLO payload first. A
  /// payload that does not decode is a refusal with `bad_manifest`, counted in `rejected_manifests`,
  /// and it leaves the host unready for the same reason a refused version does.
  HandshakeReport handshake_from_hello(const std::uint8_t* payload, std::uint32_t bytes);

  bool ready() const { return ready_; }
  const HandshakeReport& handshake_report() const { return handshake_; }
  ProtocolVersion agreed_version() const { return handshake_.agreed; }
  const CapabilitySet& capabilities() const { return capabilities_; }
  const HostLimits& limits() const { return limits_; }
  const HostStats& stats() const { return stats_; }
  std::uint32_t in_flight() const { return in_flight_; }

  /// When the last *complete* frame arrived, in the caller's clock. A supervisor needs to tell "the
  /// plugin is thinking" from "the plugin has stopped talking", and the host is the only thing that
  /// sees the difference. Zero until the first frame.
  std::uint64_t last_frame_ms() const { return last_frame_ms_; }

  /// How a finished call ended, or `kPending`. A call id that is not live answers `kPending` - it is
  /// the caller's job to remember what it still waits for, and pretending otherwise would hide a
  /// stale id instead of counting it.
  CallOutcome outcome(CallId call) const;

  /// Sends one request. Refusals are decided here, before a single byte moves: not ready, no
  /// capability, no free slot, payload over the limit.
  CallId call(RequestType type, const std::uint8_t* payload, std::uint32_t bytes,
              std::uint64_t now_ms);

  /// Reads what the transport has, completes timeouts and delivers finished calls to `sink`.
  /// Returns how many calls finished in this poll. `byte_budget` bounds the work per frame.
  std::uint32_t poll(std::uint64_t now_ms, std::uint32_t byte_budget, ReplySink* sink);

  /// Sends one heartbeat frame. Not a call: nothing is expected back and nothing is counted as one -
  /// the only thing a heartbeat proves is that the pipe still takes bytes. Returns false when the
  /// transport refused them, which is what the supervisor treats as a death.
  bool send_heartbeat();

  /// Forgets every in-flight call after the transport died: each one fails with `kPluginGone` and is
  /// counted, and `poll` reports them to the sink. `call` does this itself, so a caller that only
  /// calls never needs to; `poll` does it too, so a plugin that died between two calls is found.
  std::uint32_t abandon();

 private:
  struct Slot {
    CallId call{};
    std::uint64_t deadline_ms = 0;
    CallOutcome outcome = CallOutcome::kPending;
    bool live = false;
    bool undelivered = false;  ///< finished, the sink has not been told yet
    std::uint32_t generation = 0;
  };

  void finish(std::uint32_t slot_index, CallOutcome outcome, const std::uint8_t* payload,
              std::uint32_t bytes, ReplySink* sink);

  HostLimits limits_{};
  Transport* transport_ = nullptr;
  std::vector<Slot> slots_;
  std::vector<std::uint8_t> send_buffer_;
  std::vector<std::uint8_t> receive_buffer_;
  std::uint32_t next_slot_ = 0;
  std::uint32_t in_flight_ = 0;
  std::uint32_t receive_fill_ = 0;
  std::uint64_t last_frame_ms_ = 0;
  bool ready_ = false;
  CapabilitySet granted_{};      ///< what the caller allowed; meaningful only when checking
  bool check_granted_ = false;   ///< off unless `require_capabilities` was called
  CapabilitySet capabilities_{};
  HandshakeReport handshake_{};
  HostStats stats_{};
};

}  // namespace sculper::plugins
