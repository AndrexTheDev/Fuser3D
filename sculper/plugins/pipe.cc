// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The plugin pipe: the portable link, and the POSIX transport under it.
//
// `PipePlugin` - start, handshake, pump, stop, restart - is the same on every platform: it talks to
// a `Transport` and to a `Host`, and both of those are already portable. Only `PipeTransport` is the
// operating system, so only `PipeTransport` is split: this file has the fork/exec implementation,
// `named_pipe.cc` the CreateProcessW one. A reader who wonders what Windows does differently has one
// file to open instead of a page of `#if`.

#include "pipe.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace sculper::plugins {
namespace {

/// Sleeps without pulling in <thread>: this file is linked into the host, which has no business
/// starting threads to wait for a process.
void sleep_millis(std::uint32_t millis) {
#if defined(_WIN32)
  ::Sleep(static_cast<DWORD>(millis));
#else
  struct timespec request;
  request.tv_sec = static_cast<time_t>(millis / 1000u);
  request.tv_nsec = static_cast<long>(millis % 1000u) * 1000000L;
  while (::nanosleep(&request, &request) != 0 && errno == EINTR) {
  }
#endif
}

#if !defined(_WIN32)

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

#endif  // !defined(_WIN32)

}  // namespace

#if !defined(_WIN32)

bool pipe_transport_supported() { return true; }

namespace {

/// The directory part of `path`, with its trailing slash removed, or the empty string when there is
/// none (`"plugin"` is started through `PATH`).
std::string directory_of(const char* path) {
  if (path == nullptr) return std::string();
  const std::string text(path);
  const std::size_t slash = text.find_last_of('/');
  if (slash == std::string::npos) return std::string();
  if (slash == 0) return "/";
  return text.substr(0, slash);
}

}  // namespace

SpawnResult PipeTransport::spawn(const char* program, const char* const* argv,
                                 const SandboxLimits& limits, const SandboxPolicy& policy) {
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

  // The policy the child will apply: the caller's, plus the program's own directory, because the
  // exec has to be allowed to execute it.
  SandboxPolicy effective = policy;
  if (effective.asks_for_anything()) {
    const std::string directory = directory_of(program);
    if (!directory.empty()) effective.read_only_paths.push_back(directory);
  }
  const bool wants_isolation = effective.asks_for_anything();
  if (!wants_isolation) {
    // Nothing asked for, nothing missing - and said in a word, so a log that reads
    // `isolation=false` is not mistaken for an isolation that failed.
    result.isolation.ok = true;
    result.isolation.mechanism = "none requested";
  }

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

    // And what it may reach. The same rule as above: a plugin that starts without the confinement its
    // host believes in is worse than one that does not start, so a failure here is reported and the
    // exec never happens. The one byte on the status pipe tells the parent that the policy is in
    // force - the parent cannot see the child's report any other way.
    if (wants_isolation) {
      IsolationReport report;
      if (!apply_isolation(effective, &report)) {
        const std::string message = "isolation: " + report.error;
        const ssize_t ignored = ::write(status_pipe[1], message.c_str(), message.size() + 1);
        (void)ignored;
        ::_exit(125);
      }
      // A marker byte, not a letter: the failure message below starts with "isolation: ", so a
      // letter here would be indistinguishable from a failure that happens to begin the same way -
      // which is exactly the bug this line had on the first run.
      const char kWentThrough = '\x01';
      const ssize_t ignored = ::write(status_pipe[1], &kWentThrough, 1);
      (void)ignored;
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
  if (status_bytes > 0) reason[sizeof(reason) - 1] = '\0';
  bool isolated = false;
  if (status_bytes > 0 && reason[0] == '\x01') {
    // The child applied the policy before exec. Without this byte the text below would be read as a
    // failure, and with the byte alone the report would be a claim the child never made.
    isolated = true;
    result.isolation.ok = true;
    result.isolation.files = !effective.read_only_paths.empty() || !effective.read_write_paths.empty();
    result.isolation.network = effective.deny_network;
    result.isolation.mechanism = isolation_mechanism();
    if (status_bytes == 1) {
      // Nothing else follows: read again to learn whether the child went on to fail in exec. The
      // status pipe is close-on-exec, so end-of-file here means the plugin is running.
      const ssize_t more = ::read(status_pipe[0], reason, sizeof(reason) - 1);
      if (more > 0) {
        reason[sizeof(reason) - 1] = '\0';
        result.error = std::string(reason);
        ::close(status_pipe[0]);
        ::close(to_child[1]);
        ::close(from_child[0]);
        int child_status = 0;
        ::waitpid(pid, &child_status, 0);
        result.isolation = IsolationReport{};
        return result;
      }
    }
  }
  if (status_bytes > 0 && !isolated) {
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
  // Everything the caller asked for is in force: either there was nothing to ask for, or the child
  // applied it before it exec'd - a limit that failed would have refused the exec above.
  result.limits_applied = true;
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
    term_signal_ = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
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

#endif  // !defined(_WIN32)

// ---------------------------------------------------------------------------------------------
// The link the supervisor drives - identical on both platforms
// ---------------------------------------------------------------------------------------------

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
  SpawnResult spawned = PipeTransport::spawn(program_.c_str(), argv.data(), sandbox_, policy_);
  isolation_ = spawned.isolation;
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
  // Same rule as in the session, and for the same reason: the manifest this object was built with is
  // what the plugin was expected to be, so it is also what it may announce. Without this the
  // supervisor's path would be the one door where a plugin declares its own rights.
  host_->require_capabilities(manifest_.capabilities);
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
