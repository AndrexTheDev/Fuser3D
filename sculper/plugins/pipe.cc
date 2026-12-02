// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The POSIX implementation of the plugin pipe: fork, exec, two pipes, waitpid.
//
// Windows gets the stub at the bottom: `pipe_transport_supported()` is false there, `spawn` explains
// itself in its error string, and nothing pretends to work. A named-pipe bridge is a different file
// with different failure modes (handle inheritance, job objects, the `runFullTrust` story), and it is
// not written yet.

#include "pipe.h"

#include <cerrno>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)

namespace sculper::plugins {

bool pipe_transport_supported() { return false; }

SpawnResult PipeTransport::spawn(const char* program, const char* const* argv,
                                 const SandboxLimits& limits) {
  (void)program;
  (void)argv;
  (void)limits;
  SpawnResult result;
  result.error = "the plugin pipe is not implemented on Windows yet (named-pipe bridge is open)";
  return result;
}

std::uint32_t PipeTransport::receive(std::uint8_t* out, std::uint32_t capacity) {
  (void)out;
  (void)capacity;
  return 0;
}

bool PipeTransport::send(const std::uint8_t* bytes, std::uint32_t count) {
  (void)bytes;
  (void)count;
  return false;
}

bool PipeTransport::alive() const { return false; }

void PipeTransport::stop(std::uint32_t grace_ms) { (void)grace_ms; }

PipeTransport::~PipeTransport() = default;

PipePlugin::PipePlugin(std::string program, PluginManifest manifest, const HostLimits& limits,
                       const SandboxLimits& sandbox)
    : program_(std::move(program)), manifest_(manifest), limits_(limits), sandbox_(sandbox) {
  (void)program_;
  (void)manifest_;
  (void)limits_;
  (void)sandbox_;
}

PipePlugin::~PipePlugin() = default;

bool PipePlugin::start() { return false; }
void PipePlugin::stop() {}
bool PipePlugin::alive() const { return false; }
bool PipePlugin::ping() { return false; }
std::uint32_t PipePlugin::pump(std::uint64_t now_ms, std::uint32_t byte_budget) {
  (void)now_ms;
  (void)byte_budget;
  return 0;
}
std::uint64_t PipePlugin::last_frame_ms() const { return 0; }
bool PipePlugin::busy() const { return false; }
int PipePlugin::child_pid() const { return -1; }

}  // namespace sculper::plugins

#else

#include <csignal>
#include <ctime>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace sculper::plugins {
namespace {

/// Sleeps without pulling in <thread>: this file is linked into the host, which has no business
/// starting threads to wait for a process.
void sleep_millis(std::uint32_t millis) {
  struct timespec request;
  request.tv_sec = static_cast<time_t>(millis / 1000u);
  request.tv_nsec = static_cast<long>(millis % 1000u) * 1000000L;
  while (::nanosleep(&request, &request) != 0 && errno == EINTR) {
  }
}

/// Waits up to `budget_ms` for the child to exit, in one-millisecond steps. Returns true when it is
/// gone (and reaped), false when it is still there.
bool wait_for_exit(pid_t pid, std::uint32_t budget_ms, int* exit_code) {
  int status = 0;
  for (std::uint32_t waited = 0; waited <= budget_ms; ++waited) {
    const pid_t result = ::waitpid(pid, &status, WNOHANG);
    if (result == pid) {
      *exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
      return true;
    }
    if (result < 0 && errno != EINTR) return false;
    if (waited < budget_ms) sleep_millis(1);
  }
  return false;
}

}  // namespace

bool pipe_transport_supported() { return true; }

SpawnResult PipeTransport::spawn(const char* program, const char* const* argv,
                                 const SandboxLimits& limits) {
  SpawnResult result;
  if (program == nullptr || argv == nullptr) {
    result.error = "no program to start";
    return result;
  }

  int to_child[2] = {-1, -1};
  int from_child[2] = {-1, -1};
  int status_pipe[2] = {-1, -1};
  if (::pipe(to_child) != 0) {
    result.error = std::string("pipe(): ") + std::strerror(errno);
    return result;
  }
  if (::pipe(from_child) != 0) {
    result.error = std::string("pipe(): ") + std::strerror(errno);
    ::close(to_child[0]);
    ::close(to_child[1]);
    return result;
  }
  // The third pipe exists only to answer one question: did the program actually start? The write end
  // is close-on-exec, so the parent reads end-of-file when exec succeeded and an errno when it did
  // not. Without it, "spawn worked" and "the plugin was never there" would look the same for a poll.
  if (::pipe(status_pipe) != 0) {
    result.error = std::string("pipe(): ") + std::strerror(errno);
    ::close(to_child[0]);
    ::close(to_child[1]);
    ::close(from_child[0]);
    ::close(from_child[1]);
    return result;
  }
  ::fcntl(status_pipe[1], F_SETFD, FD_CLOEXEC);

  // A plugin that dies while the host is writing must not take the host with it. Ignoring SIGPIPE is
  // the difference between "the call failed" and "the editor closed".
  ::signal(SIGPIPE, SIG_IGN);

  const pid_t pid = ::fork();
  if (pid < 0) {
    result.error = std::string("fork(): ") + std::strerror(errno);
    ::close(to_child[0]);
    ::close(to_child[1]);
    ::close(from_child[0]);
    ::close(from_child[1]);
    ::close(status_pipe[0]);
    ::close(status_pipe[1]);
    return result;
  }

  if (pid == 0) {
    // The child: its stdin is the pipe the host writes to, its stdout the one the host reads.
    if (::dup2(to_child[0], STDIN_FILENO) < 0 || ::dup2(from_child[1], STDOUT_FILENO) < 0) {
      ::_exit(127);
    }
    ::close(to_child[0]);
    ::close(to_child[1]);
    ::close(from_child[0]);
    ::close(from_child[1]);

    // The limits belong to the child, and they are applied before it becomes the plugin. A plugin
    // that could raise them again is not limited, which is why soft and hard limits are the same.
    std::string sandbox_error;
    if (limits.limits_anything() && !apply_sandbox(limits, &sandbox_error)) {
      const ssize_t ignored = ::write(status_pipe[1], sandbox_error.c_str(),
                                      sandbox_error.size() + 1);
      (void)ignored;
      ::_exit(126);
    }

    ::execvp(program, const_cast<char* const*>(argv));

    const char* message = std::strerror(errno);
    const ssize_t ignored = ::write(status_pipe[1], message, std::strlen(message) + 1);
    (void)ignored;
    ::_exit(127);
  }

  ::close(to_child[0]);
  ::close(from_child[1]);
  ::close(status_pipe[1]);
  char reason[256] = {};
  const ssize_t status_bytes = ::read(status_pipe[0], reason, sizeof(reason) - 1);
  if (status_bytes > 0) {
    reason[sizeof(reason) - 1] = '\0';
    result.error = std::string(reason);
    ::close(status_pipe[0]);
    ::close(to_child[1]);
    ::close(from_child[0]);
    int child_status = 0;
    ::waitpid(pid, &child_status, 0);  // reap the child that never became a plugin
    return result;
  }
  ::close(status_pipe[0]);
  const int flags = ::fcntl(from_child[0], F_GETFL, 0);
  if (flags >= 0) ::fcntl(from_child[0], F_SETFL, flags | O_NONBLOCK);

  auto transport = std::unique_ptr<PipeTransport>(new PipeTransport());
  transport->write_fd_ = to_child[1];
  transport->read_fd_ = from_child[0];
  transport->pid_ = static_cast<int>(pid);
  result.transport = std::move(transport);
  return result;
}

std::uint32_t PipeTransport::receive(std::uint8_t* out, std::uint32_t capacity) {
  if (read_fd_ < 0 || out == nullptr || capacity == 0) return 0;
  for (;;) {
    const ssize_t got = ::read(read_fd_, out, capacity);
    if (got > 0) return static_cast<std::uint32_t>(got);
    if (got == 0) {
      eof_ = true;  // the plugin closed its stdout: nothing more will arrive, ever
      return 0;
    }
    if (errno == EINTR) continue;
    if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;  // nothing yet, not an error
    eof_ = true;
    return 0;
  }
}

bool PipeTransport::send(const std::uint8_t* bytes, std::uint32_t count) {
  if (write_fd_ < 0 || (bytes == nullptr && count > 0)) return false;
  std::uint32_t sent = 0;
  while (sent < count) {
    const ssize_t written = ::write(write_fd_, bytes + sent, count - sent);
    if (written > 0) {
      sent += static_cast<std::uint32_t>(written);
      continue;
    }
    if (written < 0 && errno == EINTR) continue;
    // EPIPE: the plugin closed its stdin or died. A full pipe waits rather than drops - the write is
    // blocking, and the child is reading, so this terminates.
    eof_ = true;
    return false;
  }
  return true;
}

bool PipeTransport::alive() const {
  if (pid_ <= 0 || reaped_) return false;
  int status = 0;
  const pid_t waited = ::waitpid(pid_, &status, WNOHANG);
  if (waited == pid_) {
    reaped_ = true;
    exit_code_ = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return false;
  }
  if (waited < 0 && errno != EINTR) {
    reaped_ = true;
    return false;
  }
  // Still running. If its stdout is already at end-of-file, it has stopped talking: give the caller
  // the honest answer that no further frame will arrive, but do not claim the process is reaped.
  return !eof_;
}

void PipeTransport::stop(std::uint32_t grace_ms) {
  if (write_fd_ >= 0) {
    ::close(write_fd_);
    write_fd_ = -1;  // EOF on the plugin's stdin is the polite request to shut down
  }
  if (pid_ <= 0 || reaped_) {
    if (read_fd_ >= 0) {
      ::close(read_fd_);
      read_fd_ = -1;
    }
    return;
  }
  int exit_code = -1;
  if (!wait_for_exit(static_cast<pid_t>(pid_), grace_ms, &exit_code)) {
    ::kill(static_cast<pid_t>(pid_), SIGTERM);
    if (!wait_for_exit(static_cast<pid_t>(pid_), grace_ms, &exit_code)) {
      ::kill(static_cast<pid_t>(pid_), SIGKILL);
      int status = 0;
      ::waitpid(static_cast<pid_t>(pid_), &status, 0);
      exit_code = -1;
    }
  }
  reaped_ = true;
  exit_code_ = exit_code;
  if (read_fd_ >= 0) {
    ::close(read_fd_);
    read_fd_ = -1;
  }
}

PipeTransport::~PipeTransport() {
  stop(200);
  if (read_fd_ >= 0) ::close(read_fd_);
  if (write_fd_ >= 0) ::close(write_fd_);
}

PipePlugin::PipePlugin(std::string program, PluginManifest manifest, const HostLimits& limits,
                       const SandboxLimits& sandbox)
    : program_(std::move(program)), manifest_(manifest), limits_(limits), sandbox_(sandbox) {}

PipePlugin::~PipePlugin() { stop(); }

bool PipePlugin::start() {
  stop();  // never two children: a start is a fresh process or nothing
  ++start_attempts_;

  std::vector<std::string> storage;
  storage.reserve(arguments_.size() + 1);
  storage.push_back(program_);
  for (const std::string& argument : arguments_) storage.push_back(argument);
  std::vector<char*> argv;
  argv.reserve(storage.size() + 1);
  for (std::string& text : storage) argv.push_back(text.data());
  argv.push_back(nullptr);
  SpawnResult spawned = PipeTransport::spawn(program_.c_str(), argv.data(), sandbox_);
  if (spawned.transport == nullptr) return false;
  transport_ = std::move(spawned.transport);
  host_ = std::unique_ptr<Host>(new Host(limits_, transport_.get()));

  // The plugin introduces itself before anything else. Five seconds is not a policy decision, it is
  // how long a process may take to load before we call the start failed; the supervisor's patience
  // is measured elsewhere.
  std::vector<std::uint8_t> buffer;
  constexpr std::uint32_t kHelloWaitMs = 5000;
  FrameHeader header;
  bool complete = false;
  for (std::uint32_t waited = 0; waited <= kHelloWaitMs && !complete; ++waited) {
    std::uint8_t chunk[256];
    const std::uint32_t got = transport_->receive(chunk, sizeof(chunk));
    if (got > 0) buffer.insert(buffer.end(), chunk, chunk + got);
    if (buffer.size() >= kFrameHeaderBytes && decode_header(buffer.data(), buffer.size(), &header)) {
      if (check_frame(header, limits_.max_payload_bytes) != FrameVerdict::kOk) break;
      const std::size_t total = static_cast<std::size_t>(kFrameHeaderBytes) + header.payload_bytes;
      if (buffer.size() >= total) {
        complete = buffer.size() == total;  // trailing bytes before a handshake are not a hello
        break;
      }
    }
    if (!transport_->alive() && buffer.empty()) break;
    sleep_millis(1);
  }
  if (!complete || header.type != FrameType::kHello) {
    stop();
    return false;
  }

  PluginManifest announced;
  const std::uint8_t* body = buffer.data() + kFrameHeaderBytes;
  if (decode_manifest(body, header.payload_bytes, &announced, nullptr) != ManifestVerdict::kOk) {
    stop();
    return false;
  }
  // A plugin that announces another id is another plugin, and a program path that starts the wrong
  // one is exactly the mistake this line is meant to catch.
  if (announced.plugin_id != manifest_.plugin_id) {
    stop();
    return false;
  }
  if (!host_->handshake(announced).accepted) {
    stop();
    return false;
  }
  return true;
}

void PipePlugin::stop() {
  host_.reset();  // the host must not outlive the pipe it holds
  if (transport_ != nullptr) {
    transport_->stop(200);
    transport_.reset();
  }
}

bool PipePlugin::alive() const { return transport_ != nullptr && transport_->alive(); }

bool PipePlugin::ping() { return host_ != nullptr && host_->send_heartbeat(); }

std::uint32_t PipePlugin::pump(std::uint64_t now_ms, std::uint32_t byte_budget) {
  if (host_ == nullptr) return 0;
  return host_->poll(now_ms, byte_budget, sink_);
}

std::uint64_t PipePlugin::last_frame_ms() const {
  return host_ != nullptr ? host_->last_frame_ms() : 0;
}

bool PipePlugin::busy() const { return host_ != nullptr && host_->in_flight() > 0; }

int PipePlugin::child_pid() const { return transport_ != nullptr ? transport_->child_pid() : -1; }

}  // namespace sculper::plugins

#endif  // defined(_WIN32)
