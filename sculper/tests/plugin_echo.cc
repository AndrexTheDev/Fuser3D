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

#if defined(_WIN32)

// The bridge is POSIX-only for now (see sculper/plugins/pipe.h); on Windows this program exists so
// the build stays uniform and exits without pretending to be a plugin.
int main() { return 0; }

#else

#include "../plugins/host.h"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unistd.h>
#include <vector>

namespace {

using namespace sculper::plugins;

bool read_all(int fd, std::uint8_t* out, std::size_t bytes) {
  std::size_t fill = 0;
  while (fill < bytes) {
    const ssize_t got = ::read(fd, out + fill, bytes - fill);
    if (got == 0) return false;  // the host closed the pipe: nothing left to answer
    if (got < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    fill += static_cast<std::size_t>(got);
  }
  return true;
}

bool write_all(int fd, const std::uint8_t* in, std::size_t bytes) {
  std::size_t done = 0;
  while (done < bytes) {
    const ssize_t written = ::write(fd, in + done, bytes - done);
    if (written <= 0) {
      if (written < 0 && errno == EINTR) continue;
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
  return write_all(STDOUT_FILENO, frame.data(), frame.size());
}

}  // namespace

int main() {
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
    if (!read_all(STDIN_FILENO, header_bytes, kFrameHeaderBytes)) return 0;

    FrameHeader header;
    if (!decode_header(header_bytes, kFrameHeaderBytes, &header)) return 3;
    if (check_frame(header, 1u << 20) != FrameVerdict::kOk) return 3;

    payload.resize(header.payload_bytes);
    if (header.payload_bytes > 0 && !read_all(STDIN_FILENO, payload.data(), header.payload_bytes)) {
      return 0;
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

#endif
