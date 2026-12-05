// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the process boundary: a real child process, a real pipe, the real protocol.
//
// Everything here starts `plugin_echo`, a twenty-line plugin that announces itself with a HELLO frame
// and answers every call with the payload incremented by one. That is the whole point of the
// protocol: a plugin is somebody else's code, so the boundary has to be provable with twenty lines
// of it.
//
// The claims: the manifest arrives over the pipe and decodes, a call round-trips and its bytes come
// back changed by exactly the child, the host's byte budget forces real partial reads and the frame
// is still reassembled, a plugin that dies mid-call fails its calls instead of hanging them, and a
// call costs less than the two milliseconds M7 asks for - measured here rather than asserted in a
// slide.

#include "../plugins/pipe.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <cstddef>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <io.h>
#else
#include <csignal>
#include <sys/stat.h>
#include <unistd.h>
#endif

using sculper::plugins::CallId;
using sculper::plugins::CallOutcome;
using sculper::plugins::call_outcome_name;
using sculper::plugins::decode_handshake_reply;
using sculper::plugins::decode_header;
using sculper::plugins::decode_manifest;
using sculper::plugins::encode_handshake_reply;
using sculper::plugins::FrameHeader;
using sculper::plugins::FrameType;
using sculper::plugins::HandshakeReplyPayload;
using sculper::plugins::HandshakeStatus;
using sculper::plugins::Host;
using sculper::plugins::HostLimits;
using sculper::plugins::kFrameHeaderBytes;
using sculper::plugins::ManifestVerdict;
using sculper::plugins::PipeTransport;
using sculper::plugins::pipe_transport_supported;
using sculper::plugins::PluginManifest;
using sculper::plugins::ReplySink;
using sculper::plugins::RequestType;
using sculper::plugins::SpawnResult;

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

using Clock = std::chrono::steady_clock;

const char* g_argv0 = nullptr;

std::uint64_t now_ms() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch())
          .count());
}

/// Spins the host's poll loop until the sink has seen `want` finished calls or the deadline passes.
/// The spin is the test's own; the host never sleeps.
template <typename Sink>
bool pump_until(Host& host, Sink& sink, std::size_t want, int budget,
                std::chrono::milliseconds limit = std::chrono::milliseconds(10000)) {
  const Clock::time_point deadline = Clock::now() + limit;
  while (Clock::now() < deadline) {
    host.poll(now_ms(), static_cast<std::uint32_t>(budget), &sink);
    if (sink.finished >= want) return true;
  }
  // A timeout here means the pipe test could not finish a call in ten seconds. Print what the host
  // counted so a failure in CI says why instead of only "false".
  std::printf("  note: pump_until gave up after %lld ms (finished %zu of %zu, last outcome %s)\n",
              static_cast<long long>(limit.count()), sink.finished, want,
              call_outcome_name(sink.last_outcome));
  return false;
}

class CountingSink : public ReplySink {
 public:
  void on_reply(CallId call, const std::uint8_t* payload, std::uint32_t bytes) override {
    ++finished;
    last_call = call;
    last_payload.assign(payload, payload + bytes);
    last_outcome = CallOutcome::kOk;
  }
  void on_failure(CallId call, CallOutcome reason) override {
    ++finished;
    last_call = call;
    last_failure = reason;
    last_outcome = reason;
  }

  std::size_t finished = 0;
  CallId last_call{};
  std::vector<std::uint8_t> last_payload;
  CallOutcome last_outcome = CallOutcome::kPending;
  CallOutcome last_failure = CallOutcome::kPending;
};

bool executable(const std::string& path) {
#if defined(_WIN32)
  return _access(path.c_str(), 0) == 0;
#else
  return ::access(path.c_str(), X_OK) == 0;
#endif
}

/// The value of an environment variable, or an empty string. `getenv` is deprecated in MSVC's own
/// words (C4996), and this project builds with warnings as errors, so the safe variant is used there.
std::string env_value(const char* name) {
#if defined(_MSC_VER)
  char* buffer = nullptr;
  std::size_t size = 0;
  if (::_dupenv_s(&buffer, &size, name) == 0 && buffer != nullptr) {
    const std::string value(buffer);
    std::free(buffer);
    return value;
  }
  return std::string();
#else
  const char* value = std::getenv(name);
  return value != nullptr ? std::string(value) : std::string();
#endif
}

/// The plugin binary lives next to this one (CMake) or one directory down (the standalone make
/// build). `SCULPER_PLUGIN_ECHO` overrides everything, which is what a packaging test would use.
std::string plugin_path(const char* argv0) {
  const std::string from_env = env_value("SCULPER_PLUGIN_ECHO");
  if (!from_env.empty()) return from_env;
#if defined(_WIN32)
  const std::string suffix = ".exe";
#else
  const std::string suffix;
#endif
  std::vector<std::string> candidates = {"./plugin_echo" + suffix, "./build/plugin_echo" + suffix,
                                         "../plugin_echo" + suffix};
  if (argv0 != nullptr) {
    const std::string self(argv0);
    const std::size_t slash = self.find_last_of('/');
    if (slash != std::string::npos) {
      candidates.insert(candidates.begin(), self.substr(0, slash + 1) + "plugin_echo" + suffix);
    }
  }
  for (const std::string& candidate : candidates) {
    if (executable(candidate)) return candidate;
  }
  return std::string();
}

/// Ends the child without a goodbye. The test needs a death in the middle of a call, and the shortest
/// honest way to ask for one is the platform's own: SIGKILL on POSIX, TerminateProcess on Windows.
bool terminate_child(PipeTransport& transport) {
  const int pid = transport.child_pid();
  if (pid <= 0) return false;
#if defined(_WIN32)
  HANDLE process = ::OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid));
  if (process == nullptr) return false;
  const BOOL killed = ::TerminateProcess(process, 1);
  ::CloseHandle(process);
  return killed != FALSE;
#else
  return ::kill(pid, SIGKILL) == 0;
#endif
}

SpawnResult start_plugin(const std::string& path, const std::vector<std::string>& arguments = {}) {
  std::vector<std::string> storage;
  storage.push_back(path);
  for (const std::string& argument : arguments) storage.push_back(argument);
  std::vector<const char*> argv;
  argv.reserve(storage.size() + 1);
  for (const std::string& text : storage) argv.push_back(text.c_str());
  argv.push_back(nullptr);
  return PipeTransport::spawn(storage.front().c_str(), argv.data());
}

/// Reads one frame straight off the pipe. Used only for the HELLO, before the host takes the
/// transport over: the test plays the host for exactly one frame.
bool read_frame(PipeTransport& transport, FrameHeader* header, std::vector<std::uint8_t>* payload,
                std::chrono::milliseconds limit = std::chrono::milliseconds(10000)) {
  std::vector<std::uint8_t> buffer;
  const Clock::time_point deadline = Clock::now() + limit;
  while (Clock::now() < deadline) {
    std::uint8_t chunk[256];
    const std::uint32_t got = transport.receive(chunk, sizeof(chunk));
    if (got > 0) buffer.insert(buffer.end(), chunk, chunk + got);
    if (buffer.size() >= kFrameHeaderBytes) {
      FrameHeader decoded;
      if (decode_header(buffer.data(), buffer.size(), &decoded) &&
          buffer.size() >= static_cast<std::size_t>(kFrameHeaderBytes) + decoded.payload_bytes) {
        *header = decoded;
        const std::ptrdiff_t header_bytes = static_cast<std::ptrdiff_t>(kFrameHeaderBytes);
        const std::ptrdiff_t total = header_bytes + static_cast<std::ptrdiff_t>(decoded.payload_bytes);
        payload->assign(buffer.begin() + header_bytes, buffer.begin() + total);
        return true;
      }
    }
  }
  return false;
}

// ---------------------------------------------------------------------------------------------
// The seam itself
// ---------------------------------------------------------------------------------------------

void test_the_bridge_says_whether_it_can_start_a_process() {
  CHECK(pipe_transport_supported());

  // A program that does not exist must fail with the OS's words, not with a null dereference. On
  // POSIX that answer arrives through the status pipe (fork succeeded, exec did not); on Windows
  // CreateProcessW returns it. Same claim, two mechanisms, one test.
#if defined(_WIN32)
  const std::string missing_path = "C:\\nonexistent\\sculper-plugin.exe";
#else
  const std::string missing_path = "/nonexistent/sculper-plugin";
#endif
  const SpawnResult missing = start_plugin(missing_path);
  CHECK(missing.transport == nullptr);
  CHECK(!missing.error.empty());

  const SpawnResult no_program = PipeTransport::spawn(nullptr, nullptr);
  CHECK(no_program.transport == nullptr);
  CHECK(!no_program.error.empty());
}

void test_a_child_process_announces_itself_over_a_real_pipe() {
  const std::string path = plugin_path(g_argv0);
  if (path.empty()) {
    std::printf("  note: plugin_echo not found next to the test - skipping the pipe tests\n");
    return;
  }
  SpawnResult spawned = start_plugin(path);
  CHECK(spawned.error.empty());
  if (spawned.transport == nullptr) return;
  PipeTransport& transport = *spawned.transport;
  CHECK(transport.child_pid() > 0);
  CHECK(transport.alive());

  FrameHeader header;
  std::vector<std::uint8_t> payload;
  CHECK(read_frame(transport, &header, &payload));
  CHECK(header.type == FrameType::kHello);
  CHECK(header.payload_bytes == 12);
  CHECK(payload.size() == 12);

  // The manifest the child sent, decoded by the same function the host uses.
  PluginManifest manifest;
  std::uint32_t unknown = 1;
  CHECK(decode_manifest(payload.data(), payload.size(), &manifest, &unknown) == ManifestVerdict::kOk);
  CHECK(unknown == 0);
  CHECK(manifest.version == (sculper::plugins::ProtocolVersion{1, 1}));
  CHECK(manifest.plugin_id == 0x5C0DE001u);
  CHECK(manifest.capabilities.count() == 5);
  CHECK(manifest.capabilities.has(sculper::plugins::Capability::kUiPanel));

  // And the host negotiates with it: 1.1 is inside 1.0 - 1.3, so the agreed version is 1.1.
  Host host(HostLimits{}, &transport);
  const auto report = host.handshake(manifest);
  CHECK(report.accepted);
  CHECK(report.agreed == (sculper::plugins::ProtocolVersion{1, 1}));
  CHECK(host.ready());

  // The answer the plugin would get: eight bytes it can decode.
  std::uint8_t reply_bytes[16]{};
  CHECK(encode_handshake_reply(report, reply_bytes, sizeof(reply_bytes)) == 8);
  HandshakeReplyPayload decoded;
  CHECK(decode_handshake_reply(reply_bytes, 8, &decoded));
  CHECK(decoded.status == HandshakeStatus::kAccepted);
  CHECK(decoded.agreed == (sculper::plugins::ProtocolVersion{1, 1}));

  transport.stop(200);
  CHECK(transport.exit_code() == 0);  // closing stdin is enough: the plugin exits cleanly
  CHECK(!transport.alive());
}

void test_a_call_round_trips_through_the_pipe() {
  const std::string path = plugin_path(g_argv0);
  if (path.empty()) return;
  SpawnResult spawned = start_plugin(path);
  if (spawned.transport == nullptr) return;
  PipeTransport& transport = *spawned.transport;

  FrameHeader header;
  std::vector<std::uint8_t> hello;
  CHECK(read_frame(transport, &header, &hello));
  PluginManifest manifest;
  CHECK(decode_manifest(hello.data(), hello.size(), &manifest, nullptr) == ManifestVerdict::kOk);

  HostLimits limits;
  limits.call_timeout_ms = 5000;  // this test spins on a real process; the deadline is the test's
  Host host(limits, &transport);
  CHECK(host.handshake(manifest).accepted);

  const std::vector<std::uint8_t> request = {10, 20, 30};
  const CallId call = host.call(RequestType::kAddMesh, request.data(), 3, now_ms());
  CHECK(call.valid());
  CountingSink sink;
  CHECK(pump_until(host, sink, 1, 1024));
  CHECK(sink.last_outcome == CallOutcome::kOk);
  CHECK(sink.last_payload == (std::vector<std::uint8_t>{11, 21, 31}));  // the child's +1 came back
  CHECK(host.outcome(call) == CallOutcome::kOk);
  CHECK(host.stats().calls_completed == 1);
  CHECK(host.stats().bytes_out == kFrameHeaderBytes + 3);
  CHECK(host.stats().bytes_in == kFrameHeaderBytes + 3);
  CHECK(host.stats().malformed_frames == 0);
  CHECK(host.stats().stale_replies == 0);
  transport.stop(200);
}

void test_the_byte_budget_forces_real_partial_reads() {
  const std::string path = plugin_path(g_argv0);
  if (path.empty()) return;
  SpawnResult spawned = start_plugin(path);
  if (spawned.transport == nullptr) return;
  PipeTransport& transport = *spawned.transport;

  FrameHeader header;
  std::vector<std::uint8_t> hello;
  CHECK(read_frame(transport, &header, &hello));
  PluginManifest manifest;
  CHECK(decode_manifest(hello.data(), hello.size(), &manifest, nullptr) == ManifestVerdict::kOk);

  HostLimits limits;
  limits.call_timeout_ms = 5000;
  Host host(limits, &transport);
  CHECK(host.handshake(manifest).accepted);

  // A payload big enough that a five-byte budget needs many polls: a 16-byte header plus 200 bytes
  // takes at least 44 reads, and every one of them arrives in pieces.
  std::vector<std::uint8_t> request(200);
  for (std::size_t index = 0; index < request.size(); ++index) {
    request[index] = static_cast<std::uint8_t>(index & 0xFFu);
  }
  const CallId call = host.call(RequestType::kAddMesh, request.data(),
                                static_cast<std::uint32_t>(request.size()), now_ms());
  CHECK(call.valid());
  CountingSink sink;
  CHECK(pump_until(host, sink, 1, 5));
  CHECK(sink.last_payload.size() == request.size());
  bool all_incremented = true;
  for (std::size_t index = 0; index < request.size(); ++index) {
    const std::uint8_t expected = static_cast<std::uint8_t>(request[index] + 1);
    if (sink.last_payload[index] != expected) all_incremented = false;
  }
  CHECK(all_incremented);  // 200 bytes reassembled across dozens of partial reads, in order
  CHECK(host.stats().malformed_frames == 0);
  transport.stop(200);
}

void test_a_plugin_that_dies_fails_its_calls_instead_of_hanging_them() {
  const std::string path = plugin_path(g_argv0);
  if (path.empty()) return;
  // `mute`: the plugin announces itself and then reads calls without answering them, so the call is
  // guaranteed to be in flight when the process is killed. Without it this test is a race - and a
  // race that one platform wins and another loses is not a test of the transport.
  SpawnResult spawned = start_plugin(path, {"mute"});
  if (spawned.transport == nullptr) return;
  PipeTransport& transport = *spawned.transport;

  FrameHeader header;
  std::vector<std::uint8_t> hello;
  CHECK(read_frame(transport, &header, &hello));
  PluginManifest manifest;
  CHECK(decode_manifest(hello.data(), hello.size(), &manifest, nullptr) == ManifestVerdict::kOk);

  HostLimits limits;
  limits.call_timeout_ms = 30000;  // long enough that only the death can end this call
  Host host(limits, &transport);
  CHECK(host.handshake(manifest).accepted);

  const std::vector<std::uint8_t> request = {1};
  const CallId call = host.call(RequestType::kAddMesh, request.data(), 1, now_ms());
  CHECK(call.valid());
  CHECK(terminate_child(transport));  // no goodbye, no reply, no clean shutdown

  CountingSink sink;
  const Clock::time_point deadline = Clock::now() + std::chrono::seconds(4);
  while (sink.finished == 0 && Clock::now() < deadline) {
    host.poll(now_ms(), 1024, &sink);
  }
  if (sink.finished == 0) {
    std::printf(
        "  note: the death was not noticed in 4 s: child_pid=%d alive=%d eof=%d exit=%d gone=%u\n",
        transport.child_pid(), transport.alive() ? 1 : 0, transport.at_end_of_file() ? 1 : 0,
        transport.exit_code(), host.stats().plugin_gone);
  }
  CHECK(sink.finished == 1);
  CHECK(sink.last_failure == CallOutcome::kPluginGone);
  CHECK(sink.last_call == call);
  CHECK(host.outcome(call) == CallOutcome::kPluginGone);
  CHECK(host.stats().timeouts == 0);  // the death ended it, not the clock

  // After the death nothing more can be sent, and the host says so without writing.
  const CallId refused = host.call(RequestType::kAddMesh, request.data(), 1, now_ms());
  CHECK(!refused.valid());
  CHECK(host.stats().plugin_gone >= 2);
  transport.stop(200);
}

void test_a_call_costs_less_than_two_milliseconds() {
  const std::string path = plugin_path(g_argv0);
  if (path.empty()) return;
  SpawnResult spawned = start_plugin(path);
  if (spawned.transport == nullptr) return;
  PipeTransport& transport = *spawned.transport;

  FrameHeader header;
  std::vector<std::uint8_t> hello;
  CHECK(read_frame(transport, &header, &hello));
  PluginManifest manifest;
  CHECK(decode_manifest(hello.data(), hello.size(), &manifest, nullptr) == ManifestVerdict::kOk);

  HostLimits limits;
  limits.call_timeout_ms = 5000;
  Host host(limits, &transport);
  CHECK(host.handshake(manifest).accepted);

  // One warm-up call first: the first call after exec pays for the child's page faults, and putting
  // that into the measurement would measure the loader.
  const std::vector<std::uint8_t> request = {7};
  CountingSink sink;
  CHECK(host.call(RequestType::kAddMesh, request.data(), 1, now_ms()).valid());
  CHECK(pump_until(host, sink, 1, 1024));

  std::vector<double> micros;
  for (int round = 0; round < 50; ++round) {
    const Clock::time_point start = Clock::now();
    const CallId call = host.call(RequestType::kAddMesh, request.data(), 1, now_ms());
    if (!call.valid()) break;
    if (!pump_until(host, sink, sink.finished + 1, 1024)) break;
    const double elapsed =
        std::chrono::duration<double, std::micro>(Clock::now() - start).count();
    micros.push_back(elapsed);
  }
  CHECK(micros.size() == 50);
  if (!micros.empty()) {
    std::sort(micros.begin(), micros.end());
    const double median = micros[micros.size() / 2];
    const double worst = micros.back();
    std::printf("  measured: median %.1f us, worst %.1f us per call over a real pipe (%zu calls)\n",
                median, worst, micros.size());
    CHECK(median < 2000.0);  // M7's exit criterion, on this machine and this plugin
    CHECK(sink.last_payload == (std::vector<std::uint8_t>{8}));
  }
  transport.stop(200);
}

void run_all() {
  test_the_bridge_says_whether_it_can_start_a_process();
  test_a_child_process_announces_itself_over_a_real_pipe();
  test_a_call_round_trips_through_the_pipe();
  test_the_byte_budget_forces_real_partial_reads();
  test_a_plugin_that_dies_fails_its_calls_instead_of_hanging_them();
  test_a_call_costs_less_than_two_milliseconds();
}

}  // namespace

int main(int argc, char** argv) {
  std::printf("plugin pipe\n");
  (void)argc;
  g_argv0 = argv != nullptr && argc > 0 ? argv[0] : nullptr;
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
