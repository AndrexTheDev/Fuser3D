// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Windows half of the process boundary: CreateProcessW, anonymous pipes, an inherited handle list.
//
// There is no `fork` here, and the first thing that follows from it is a simplification: on POSIX the
// parent needs a third pipe with FD_CLOEXEC to find out whether `exec` succeeded, because `fork`
// always succeeds and a failed `exec` is invisible afterwards. `CreateProcessW` reports the failure
// itself, synchronously, with an error code - so on Windows "the program does not exist" is an answer
// instead of a pipe to read.
//
// The second thing that follows is the risk. A child on Windows inherits every *inheritable* handle
// the parent holds, which in an editor is a lot of handles it has no business seeing. The child
// therefore gets an explicit `PROC_THREAD_ATTRIBUTE_HANDLE_LIST`: three handles, nothing else. That is
// the whole of the "Handle-Vererbung" item in the roadmap, and it is the difference between a plugin
// that can write into a log file the editor opened and one that cannot.
//
// The third thing is how the limits arrive. There is no "inside the child" moment to set them in, so
// the process is created **suspended**, put into a job object (`sandbox_win.cc`) and resumed only
// afterwards: a plugin that ran for a microsecond before it was boxed would be a plugin that was
// never boxed. If the job cannot be created or the assignment fails, the plugin is not started - the
// same stance as POSIX, where a limit that cannot be applied refuses the exec. What Windows cannot
// express at all (a file-size and a handle-count limit) is not hidden: `SpawnResult::limits_applied`
// is false for a request that names one.

#if defined(_WIN32)

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "pipe.h"

namespace sculper::plugins {
namespace {

/// The OS's own words for an error code, without the trailing newline Windows likes to add.
std::string error_text(unsigned long code) {
  char* buffer = nullptr;
  const DWORD length = ::FormatMessageA(
      FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr, code, 0, reinterpret_cast<char*>(&buffer), 0, nullptr);
  std::string text = length > 0 && buffer != nullptr ? std::string(buffer, length)
                                                     : "error " + std::to_string(code);
  if (buffer != nullptr) ::LocalFree(buffer);
  while (!text.empty() && (text.back() == '\r' || text.back() == '\n' || text.back() == ' ')) {
    text.pop_back();
  }
  return text;
}

/// One argument, quoted the way the C runtime splits a command line again.
///
/// The rule is not "wrap it in quotes": a backslash before a quote has to be doubled, and a run of
/// backslashes before the closing quote has to be doubled too, or an argument ending in a backslash
/// - a Windows path, that is - swallows the quote and the plugin receives a different argv. This is
/// the algorithm from the runtime's documentation, written out because getting it half right is
/// invisible until somebody's path has a space in it.
void append_quoted(std::string* out, const std::string& argument) {
  if (!argument.empty() && argument.find_first_of(" \t\n\v\"") == std::string::npos) {
    out->append(argument);
    return;
  }
  out->push_back('"');
  std::size_t backslashes = 0;
  for (const char character : argument) {
    if (character == '\\') {
      ++backslashes;
      continue;
    }
    if (character == '"') {
      out->append(backslashes * 2 + 1, '\\');
      out->push_back('"');
      backslashes = 0;
      continue;
    }
    out->append(backslashes, '\\');
    backslashes = 0;
    out->push_back(character);
  }
  out->append(backslashes * 2, '\\');
  out->push_back('"');
}

/// UTF-8 in, UTF-16 out. The public API takes `const char*` because the rest of the project does; the
/// Win32 call that starts a process wants wide characters, and a plugin path with an umlaut in it is
/// a normal thing on this platform. Going through the ANSI code page here would work on the machine
/// it was tested on and fail on the next one.
std::wstring widen(const std::string& text) {
  if (text.empty()) return std::wstring();
  const int length = static_cast<int>(text.size());
  const int needed = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), length, nullptr, 0);
  if (needed <= 0) return std::wstring();
  std::wstring wide(static_cast<std::size_t>(needed), L'\0');
  ::MultiByteToWideChar(CP_UTF8, 0, text.data(), length, wide.data(), needed);
  return wide;
}

void close_handle(HANDLE* handle) {
  if (*handle != nullptr) {
    ::CloseHandle(*handle);
    *handle = nullptr;
  }
}

}  // namespace

bool pipe_transport_supported() { return true; }

SpawnResult PipeTransport::spawn(const char* program, const char* const* argv,
                                 const SandboxLimits& limits, const SandboxPolicy& policy) {
  SpawnResult result;
  if (program == nullptr || argv == nullptr) {
    result.error = "no program to start";
    return result;
  }

  // The AppContainer is prepared before anything else exists: its SID goes into the attribute list
  // below, and the process is created inside it - a process cannot enter a container later, so this
  // is the only moment the policy can be made true.
  result.isolation.mechanism = isolation_mechanism();
  const bool wants_isolation = policy.asks_for_anything();
  void* container = nullptr;
  if (wants_isolation) {
    container = isolation_prepare_container(policy, &result.isolation.error);
    if (container == nullptr) {
      result.error = "isolation: " + result.isolation.error;
      result.isolation = IsolationReport{};
      result.isolation.mechanism = isolation_mechanism();
      result.isolation.error = result.error;
      return result;
    }
  }

  SECURITY_ATTRIBUTES inheritable{};
  inheritable.nLength = sizeof(inheritable);
  inheritable.bInheritHandle = TRUE;
  inheritable.lpSecurityDescriptor = nullptr;

  HANDLE to_child_read = nullptr;
  HANDLE to_child_write = nullptr;
  HANDLE from_child_read = nullptr;
  HANDLE from_child_write = nullptr;
  if (::CreatePipe(&to_child_read, &to_child_write, &inheritable, 0) == FALSE) {
    result.error = "CreatePipe: " + error_text(::GetLastError());
    isolation_release_container(container);
    return result;
  }
  if (::CreatePipe(&from_child_read, &from_child_write, &inheritable, 0) == FALSE) {
    result.error = "CreatePipe: " + error_text(::GetLastError());
    close_handle(&to_child_read);
    close_handle(&to_child_write);
    isolation_release_container(container);
    return result;
  }
  // The child gets the two ends it should have and nothing else, so the host's ends stop being
  // inheritable the moment they exist.
  if (::SetHandleInformation(to_child_write, HANDLE_FLAG_INHERIT, 0) == FALSE ||
      ::SetHandleInformation(from_child_read, HANDLE_FLAG_INHERIT, 0) == FALSE) {
    result.error = "SetHandleInformation: " + error_text(::GetLastError());
    close_handle(&to_child_read);
    close_handle(&to_child_write);
    close_handle(&from_child_read);
    close_handle(&from_child_write);
    return result;
  }

  // stderr stays the host's stderr - a plugin's diagnostics belong in the editor's log - but the
  // handle the editor holds is usually not inheritable, so it is duplicated into one that is.
  HANDLE child_stderr = nullptr;
  if (::DuplicateHandle(::GetCurrentProcess(), ::GetStdHandle(STD_ERROR_HANDLE),
                        ::GetCurrentProcess(), &child_stderr, 0, TRUE,
                        DUPLICATE_SAME_ACCESS) == FALSE) {
    child_stderr = nullptr;  // no stderr is survivable; a spawned process without stdin is not
  }

  std::string command_line;
  for (std::size_t index = 0; argv[index] != nullptr; ++index) {
    if (index > 0) command_line.push_back(' ');
    append_quoted(&command_line, argv[index]);
  }
  if (command_line.empty()) append_quoted(&command_line, program);
  std::wstring wide_command = widen(command_line);
  if (wide_command.empty()) {
    result.error = "the command line is not valid UTF-8";
    close_handle(&to_child_read);
    close_handle(&to_child_write);
    close_handle(&from_child_read);
    close_handle(&from_child_write);
    close_handle(&child_stderr);
    return result;
  }

  // The handle list: exactly the three the child needs. Without it, `bInheritHandles = TRUE` hands
  // over everything the editor has open.
  HANDLE inherited[] = {to_child_read, from_child_write,
                        child_stderr != nullptr ? child_stderr : ::GetStdHandle(STD_ERROR_HANDLE)};
  // One attribute always (the handle list), a second one when the plugin is confined. The count is
  // not a hint: a list created for one attribute refuses the second one with ERROR_GEN_FAILURE, which
  // is exactly how the AppContainer failed on its first run.
  const DWORD attribute_count = container != nullptr ? 2 : 1;
  SIZE_T attribute_bytes = 0;
  ::InitializeProcThreadAttributeList(nullptr, attribute_count, 0, &attribute_bytes);
  std::vector<unsigned char> attribute_storage(attribute_bytes);
  auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attribute_storage.data());
  if (::InitializeProcThreadAttributeList(attributes, attribute_count, 0, &attribute_bytes) == FALSE) {
    result.error = "InitializeProcThreadAttributeList: " + error_text(::GetLastError());
    close_handle(&to_child_read);
    close_handle(&to_child_write);
    close_handle(&from_child_read);
    close_handle(&from_child_write);
    close_handle(&child_stderr);
    return result;
  }
  const std::size_t inherited_count = child_stderr != nullptr ? 3 : 2;
  if (::UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                  inherited_count * sizeof(HANDLE), nullptr, nullptr) == FALSE) {
    result.error = "UpdateProcThreadAttribute: " + error_text(::GetLastError());
    ::DeleteProcThreadAttributeList(attributes);
    close_handle(&to_child_read);
    close_handle(&to_child_write);
    close_handle(&from_child_read);
    close_handle(&from_child_write);
    close_handle(&child_stderr);
    isolation_release_container(container);
    return result;
  }

  if (container != nullptr) {
    std::string attach_error;
    if (!isolation_attach_container(container, attributes, &attach_error)) {
      result.error = "isolation: " + attach_error;
      ::DeleteProcThreadAttributeList(attributes);
      isolation_release_container(container);
      close_handle(&child_stderr);
      close_handle(&to_child_read);
      close_handle(&to_child_write);
      close_handle(&from_child_read);
      close_handle(&from_child_write);
      return result;
    }
  }

  STARTUPINFOEXW startup{};
  startup.StartupInfo.cb = sizeof(startup);
  startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  startup.StartupInfo.hStdInput = to_child_read;
  startup.StartupInfo.hStdOutput = from_child_write;
  startup.StartupInfo.hStdError = child_stderr;
  startup.lpAttributeList = attributes;

  // The job has to exist before the process does - a job is assigned to a process, not created by it.
  void* job = nullptr;
  if (limits.limits_anything()) {
    std::string job_error;
    job = sandbox_create_job(limits, &job_error);
    if (job == nullptr) {
      result.error = job_error;
      ::DeleteProcThreadAttributeList(attributes);
      close_handle(&child_stderr);
      close_handle(&to_child_read);
      close_handle(&to_child_write);
      close_handle(&from_child_read);
      close_handle(&from_child_write);
      isolation_release_container(container);
      return result;
    }
  }

  DWORD creation_flags = EXTENDED_STARTUPINFO_PRESENT;
  if (job != nullptr) creation_flags |= CREATE_SUSPENDED;  // boxed first, running second

  PROCESS_INFORMATION process{};
  const BOOL started = ::CreateProcessW(nullptr, wide_command.data(), nullptr, nullptr, TRUE,
                                        creation_flags, nullptr, nullptr, &startup.StartupInfo,
                                        &process);
  const DWORD spawn_error = ::GetLastError();
  ::DeleteProcThreadAttributeList(attributes);
  // The capability block was consumed by CreateProcess; the SID is ours to free.
  isolation_release_container(container);
  close_handle(&child_stderr);

  // The child's ends are the child's now, whether it started or not.
  close_handle(&to_child_read);
  close_handle(&from_child_write);

  if (started == FALSE) {
    result.error = "CreateProcess: " + error_text(spawn_error);
    close_handle(&to_child_write);
    close_handle(&from_child_read);
    sandbox_close_job(job);
    return result;
  }

  if (job != nullptr) {
    std::string assign_error;
    const bool assigned = sandbox_assign_job(job, process.hProcess, &assign_error);
    // Resume only after the assignment, and end the process if anything went wrong: a suspended
    // process that never runs would look like a plugin that hung on startup.
    const bool resumed = assigned && ::ResumeThread(process.hThread) != static_cast<DWORD>(-1);
    if (!resumed) {
      result.error = assigned ? "ResumeThread: " + error_text(::GetLastError()) : assign_error;
      ::TerminateProcess(process.hProcess, 1);
      ::WaitForSingleObject(process.hProcess, 5000);
      close_handle(&process.hProcess);
      close_handle(&process.hThread);
      close_handle(&to_child_write);
      close_handle(&from_child_read);
      sandbox_close_job(job);
      return result;
    }
  }
  close_handle(&process.hThread);  // only the process handle is useful: waiting, exiting, ending it

  auto transport = std::unique_ptr<PipeTransport>(new PipeTransport());
  transport->write_handle_ = to_child_write;
  transport->read_handle_ = from_child_read;
  transport->process_handle_ = process.hProcess;
  transport->job_handle_ = job;
  transport->pid_ = static_cast<int>(process.dwProcessId);
  // The job is in force; whether it says everything the caller asked for is a different question,
  // and Windows has no file-size or handle-count limit to answer with.
  result.limits_applied = sandbox_can_express(limits);
  // The container was attached before the process existed, which is the only way this platform can
  // be honest about it. `network` follows the policy: no capabilities means no sockets.
  if (wants_isolation) {
    result.isolation.ok = true;
    result.isolation.files = true;
    result.isolation.network = policy.deny_network;
    result.isolation.mechanism = isolation_mechanism();
  } else {
    result.isolation.ok = true;
    result.isolation.mechanism = "none requested";
  }
  result.transport = std::move(transport);
  return result;
}

std::uint32_t PipeTransport::receive(std::uint8_t* out, std::uint32_t capacity) {
  if (read_handle_ == nullptr || out == nullptr || capacity == 0) return 0;
  HANDLE read_handle = static_cast<HANDLE>(read_handle_);
  // Anonymous pipes have no overlapped I/O, so "would this block?" is answered by peeking: the byte
  // count that is already there. Zero bytes is not end-of-file - the peek *fails* with
  // ERROR_BROKEN_PIPE once every write end is closed, and that is the only reliable end.
  DWORD available = 0;
  if (::PeekNamedPipe(read_handle, nullptr, 0, nullptr, &available, nullptr) == FALSE) {
    const DWORD code = ::GetLastError();
    if (code == ERROR_BROKEN_PIPE || code == ERROR_PIPE_NOT_CONNECTED) {
      eof_ = true;
    }
    return 0;  // any other failure is "nothing yet"; the caller's clock decides what that means
  }
  if (available == 0) return 0;
  DWORD got = 0;
  const DWORD want = available < static_cast<DWORD>(capacity) ? available
                                                              : static_cast<DWORD>(capacity);
  if (::ReadFile(read_handle, out, want, &got, nullptr) == FALSE) {
    const DWORD code = ::GetLastError();
    if (code == ERROR_BROKEN_PIPE || code == ERROR_PIPE_NOT_CONNECTED) eof_ = true;
    return 0;
  }
  return static_cast<std::uint32_t>(got);
}

bool PipeTransport::send(const std::uint8_t* bytes, std::uint32_t count) {
  if (write_handle_ == nullptr || (bytes == nullptr && count > 0)) return false;
  HANDLE write_handle = static_cast<HANDLE>(write_handle_);
  std::uint32_t sent = 0;
  while (sent < count) {
    DWORD written = 0;
    const DWORD chunk = static_cast<DWORD>(count - sent);
    if (::WriteFile(write_handle, bytes + sent, chunk, &written, nullptr) == FALSE) {
      // ERROR_BROKEN_PIPE / ERROR_NO_DATA: the plugin closed its stdin or died. Same meaning as
      // EPIPE on POSIX - the plugin is gone, and the call that was writing fails instead of
      // hanging. The editor is not killed for it, because Windows has no SIGPIPE to kill it with.
      const DWORD code = ::GetLastError();
      if (code == ERROR_BROKEN_PIPE || code == ERROR_NO_DATA || code == ERROR_PIPE_NOT_CONNECTED) {
        eof_ = true;
      }
      return false;
    }
    if (written == 0) return false;  // a zero-length write that "succeeded" would spin forever
    sent += static_cast<std::uint32_t>(written);
  }
  return true;
}

bool PipeTransport::alive() const {
  if (process_handle_ == nullptr || reaped_) return false;
  HANDLE process_handle = static_cast<HANDLE>(process_handle_);
  if (::WaitForSingleObject(process_handle, 0) == WAIT_OBJECT_0) {
    DWORD code = 0;
    reaped_ = true;
    exit_code_ = ::GetExitCodeProcess(process_handle, &code) != FALSE ? static_cast<int>(code) : -1;
    return false;
  }
  // Still running. If its stdout is already broken, it has stopped talking: no further frame will
  // arrive, and the caller is told so without the process being called reaped.
  return !eof_;
}

void PipeTransport::stop(std::uint32_t grace_ms) {
  if (write_handle_ != nullptr) {
    // Closing the child's stdin is the same polite request it is on POSIX: a plugin that reads to
    // end-of-file sees the end and can exit cleanly.
    HANDLE write_handle = static_cast<HANDLE>(write_handle_);
    ::CloseHandle(write_handle);
    write_handle_ = nullptr;
  }
  if (process_handle_ == nullptr || reaped_) {
    close_handle(&read_handle_);
    return;
  }
  HANDLE process_handle = static_cast<HANDLE>(process_handle_);
  int code = -1;
  if (::WaitForSingleObject(process_handle, grace_ms) == WAIT_OBJECT_0) {
    DWORD exit_code = 0;
    code = ::GetExitCodeProcess(process_handle, &exit_code) != FALSE ? static_cast<int>(exit_code)
                                                                    : -1;
  } else {
    // One rung fewer than POSIX: there is no SIGTERM for a process that never had a console, so the
    // step after the grace period is the end of the process, and the exit code says so (-1, as a
    // signal-killed child reports on POSIX).
    ::TerminateProcess(process_handle, 1);
    ::WaitForSingleObject(process_handle, 5000);
    code = -1;
  }
  reaped_ = true;
  exit_code_ = code;
  close_handle(&process_handle_);
  close_handle(&read_handle_);
  // Last, because closing the job kills whatever is still in it (`KILL_ON_JOB_CLOSE`).
  sandbox_close_job(job_handle_);
  job_handle_ = nullptr;
}

PipeTransport::~PipeTransport() {
  stop(200);
  close_handle(&read_handle_);
  close_handle(&write_handle_);
  close_handle(&process_handle_);
  sandbox_close_job(job_handle_);
  job_handle_ = nullptr;
}

}  // namespace sculper::plugins

#endif  // defined(_WIN32)
