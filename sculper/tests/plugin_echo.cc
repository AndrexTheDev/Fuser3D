// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A plugin process, for the tests. It speaks the protocol on stdin/stdout: it announces itself with a
// HELLO frame carrying an encoded manifest, answers every call with the payload incremented by one
// (which proves the bytes went through the pipe, through the host, and back, in that order), and
// exits when its stdin closes.
//
// Deliberately small. What is under test is the pipe, the framing, the manifest codec and the host's
// call table - not a plugin, which is the point: a plugin is somebody else's code, so the protocol
// has to be provable with twenty lines of it.
//
// It builds on both platforms the bridge supports, because it is the other end of that bridge: a
// Windows transport tested against a POSIX program would be tested against nothing.
//
// One flag, `mute`: the plugin announces itself and then never answers again. That is the plugin the
// death test needs - one that has a call in flight and cannot have answered it yet - and it makes the
// test deterministic instead of a race. Killing a plugin that answers in microseconds only proves
// that the kill lost the race on some machines and won it on others.

#include "../plugins/host.h"

#include <cstddef>
#include <cstdint>
#include <vector>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#else
#include <cerrno>
#include <cstring>
#include <unistd.h>
#endif

namespace {

using namespace sculper::plugins;

#if defined(_WIN32)
constexpr int kIn = 0;  // the CRT's names for the two descriptors: the numbers match POSIX, the
constexpr int kOut = 1;
int io_read(int fd, std::uint8_t* out, std::size_t bytes) {
  return ::_read(fd, out, static_cast<unsigned int>(bytes));
}
int io_write(int fd, const std::uint8_t* in, std::size_t bytes) {
  return ::_write(fd, in, static_cast<unsigned int>(bytes));
}
bool interrupted() { return false; }  // the CRT retries an interrupted pipe read itself
#else
constexpr int kIn = STDIN_FILENO;
constexpr int kOut = STDOUT_FILENO;
long io_read(int fd, std::uint8_t* out, std::size_t bytes) { return ::read(fd, out, bytes); }
long io_write(int fd, const std::uint8_t* in, std::size_t bytes) { return ::write(fd, in, bytes); }
bool interrupted() { return errno == EINTR; }
#endif

bool read_all(int fd, std::uint8_t* out, std::size_t bytes) {
  std::size_t fill = 0;
  while (fill < bytes) {
    const auto got = io_read(fd, out + fill, bytes - fill);
    if (got == 0) return false;  // the host closed the pipe: nothing left to answer
    if (got < 0) {
      if (interrupted()) continue;
      return false;  // ERROR_BROKEN_PIPE reads as a failure here, and it means the same thing
    }
    fill += static_cast<std::size_t>(got);
  }
  return true;
}

bool write_all(int fd, const std::uint8_t* in, std::size_t bytes) {
  std::size_t done = 0;
  while (done < bytes) {
    const auto written = io_write(fd, in + done, bytes - done);
    if (written <= 0) {
      if (written < 0 && interrupted()) continue;
      return false;
    }
    done += static_cast<std::size_t>(written);
  }
  return true;
}

bool send_frame(FrameType type, std::uint32_t id, const std::uint8_t* payload,
                std::uint32_t bytes) {
  std::vector<std::uint8_t> frame(static_cast<std::size_t>(kFrameHeaderBytes) + bytes);
  FrameHeader header;
  header.type = type;
  header.id = id;
  header.payload_bytes = bytes;
  if (encode_frame(header, payload, frame.size(), frame.data()) != frame.size()) return false;
  return write_all(kOut, frame.data(), frame.size());
}

}  // namespace

int main(int argc, char** argv) {
  bool mute = false;
  for (int index = 1; index < argc; ++index) {
    if (argv[index] != nullptr && std::strcmp(argv[index], "mute") == 0) mute = true;
  }
#if defined(_WIN32)
  // Text mode would turn every 0x0A byte inside a frame into 0x0D 0x0A and corrupt the protocol on
  // the way out, and mangle it on the way in. A pipe carries bytes; both ends say so explicitly
  // because on Windows that is not the default.
  ::_setmode(kIn, _O_BINARY);
  ::_setmode(kOut, _O_BINARY);
#endif

  // 1. Announce: version 1.1, five capabilities, a plugin id. The host decodes this with
  //    `decode_manifest` and negotiates with `handshake`.
  PluginManifest manifest;
  manifest.version = ProtocolVersion{1, 1};
  manifest.plugin_id = 0x5C0DE001u;
  manifest.capabilities.add(Capability::kGeometry);
  manifest.capabilities.add(Capability::kShading);
  manifest.capabilities.add(Capability::kSceneRead);
  manifest.capabilities.add(Capability::kSceneWrite);
  manifest.capabilities.add(Capability::kUiPanel);

  std::uint8_t hello[kManifestBytes];
  if (encode_manifest(manifest, hello, sizeof(hello)) != kManifestBytes) return 2;
  if (!send_frame(FrameType::kHello, 0, hello, kManifestBytes)) return 2;

  // 2. Serve: one frame at a time, until the host stops talking.
  std::vector<std::uint8_t> payload;
  for (;;) {
    std::uint8_t header_bytes[kFrameHeaderBytes];
    if (!read_all(kIn, header_bytes, kFrameHeaderBytes)) return 0;

    FrameHeader header;
    if (!decode_header(header_bytes, kFrameHeaderBytes, &header)) return 3;
    if (check_frame(header, 1u << 20) != FrameVerdict::kOk) return 3;

    payload.resize(header.payload_bytes);
    if (header.payload_bytes > 0 && !read_all(kIn, payload.data(), header.payload_bytes)) {
      return 0;
    }

    if (header.type == FrameType::kCall && mute) {
      continue;  // the call is read and deliberately never answered
    }
    if (header.type == FrameType::kCall) {
      for (std::uint8_t& byte : payload) byte = static_cast<std::uint8_t>(byte + 1);
      if (!send_frame(FrameType::kReply, header.id, payload.data(), header.payload_bytes)) return 4;
    } else if (header.type == FrameType::kHeartbeat) {
      if (!send_frame(FrameType::kHeartbeat, 0, nullptr, 0)) return 4;
    } else if (header.type == FrameType::kError) {
      // The host said something went wrong; a plugin that cannot fix it stops instead of looping.
      return 5;
    }
  }
}
