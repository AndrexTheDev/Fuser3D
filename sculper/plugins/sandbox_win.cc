// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Windows sandbox: the same idea as the rlimits, in a job object.
//
// The mapping is close, and it is written down instead of smoothed over:
//
//  * `address_space_bytes` -> `JOB_OBJECT_LIMIT_PROCESS_MEMORY`. That is **committed** memory, not
//    reserved address space: a Windows process can still reserve terabytes it never commits. As a
//    statement about what a plugin may *cost* that is the right number; as a statement about what it
//    may map it is not, and this comment is the difference.
//  * `cpu_seconds` -> `JOB_OBJECT_LIMIT_PROCESS_TIME`, user-mode time in 100 ns units. The job ends
//    the process when the budget is gone, which is what `RLIMIT_CPU` does with SIGXCPU then SIGKILL.
//  * `file_bytes` and `open_files` -> **nothing**. Windows has no per-process file-size or
//    handle-count limit. `sandbox_can_express` answers false for a request that names one, and
//    `SpawnResult::limits_applied` carries that to the caller - a supervisor that believes in a
//    limit it does not have is the bug this function exists to prevent.
//  * Plus one thing POSIX cannot express: `JOB_OBJECT_LIMIT_ACTIVE_PROCESS = 1`. A plugin is one
//    process; a helper it starts is refused by the kernel, which closes the classic hole of
//    "sandboxed the parent, forgot the child".
//  * `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`: when the host's handle is closed, the plugin goes with it.
//    A host that crashes does not leave a renderer spinning on somebody's laptop.
//
// The process is created suspended and put into the job before it runs a single instruction - see
// `named_pipe.cc`. Assigning after the fact would leave a window in which the plugin runs unboxed,
// and a window is all a hostile plugin needs.

#if defined(_WIN32)

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cstdint>
#include <string>

#include "sandbox.h"

namespace sculper::plugins {
namespace {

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

constexpr LONGLONG kHundredNanosecondsPerSecond = 10000000LL;

}  // namespace

void* sandbox_create_job(const SandboxLimits& limits, std::string* error) {
  const SandboxLimits sane = limits.sane();
  HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
  if (job == nullptr) {
    if (error != nullptr) *error = "CreateJobObject: " + error_text(::GetLastError());
    return nullptr;
  }

  JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
  info.BasicLimitInformation.LimitFlags =
      JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
  info.BasicLimitInformation.ActiveProcessLimit = 1;

  if (sane.address_space_bytes != 0) {
    info.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_PROCESS_MEMORY;
    info.ProcessMemoryLimit = static_cast<SIZE_T>(sane.address_space_bytes);
  }
  if (sane.cpu_seconds != 0) {
    info.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_PROCESS_TIME;
    info.BasicLimitInformation.PerProcessUserTimeLimit.QuadPart =
        static_cast<LONGLONG>(sane.cpu_seconds) * kHundredNanosecondsPerSecond;
  }

  if (::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info)) ==
      FALSE) {
    if (error != nullptr) {
      *error = "SetInformationJobObject: " + error_text(::GetLastError());
    }
    ::CloseHandle(job);
    return nullptr;
  }
  return job;
}

bool sandbox_assign_job(void* job, void* process, std::string* error) {
  if (job == nullptr || process == nullptr) {
    if (error != nullptr) *error = "no job or no process to put in it";
    return false;
  }
  if (::AssignProcessToJobObject(static_cast<HANDLE>(job), static_cast<HANDLE>(process)) == FALSE) {
    if (error != nullptr) {
      *error = "AssignProcessToJobObject: " + error_text(::GetLastError());
    }
    return false;
  }
  return true;
}

void sandbox_close_job(void* job) {
  if (job != nullptr) ::CloseHandle(static_cast<HANDLE>(job));
}

}  // namespace sculper::plugins

#endif  // defined(_WIN32)
