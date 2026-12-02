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

#if defined(_WIN32)

namespace sculper::plugins {

bool pipe_transport_supported() { return false; }

SpawnResult PipeTransport::spawn(const char* program, const char* const* argv) {
  (void)program;
  (void)argv;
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

SpawnResult PipeTransport::spawn(const char* program, const char* const* argv) {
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
    ::execvp(program, const_cast<char* const*>(argv));

    const int failure = errno;
    const ssize_t ignored = ::write(status_pipe[1], &failure, sizeof(failure));
    (void)ignored;
    ::_exit(127);
  }

  ::close(to_child[0]);
  ::close(from_child[1]);
  ::close(status_pipe[1]);
  int exec_errno = 0;
  const ssize_t status_bytes = ::read(status_pipe[0], &exec_errno, sizeof(exec_errno));
  if (status_bytes == static_cast<ssize_t>(sizeof(exec_errno))) {
    result.error = std::string("exec: ") + std::strerror(exec_errno);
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

}  // namespace sculper::plugins

#endif  // defined(_WIN32)
