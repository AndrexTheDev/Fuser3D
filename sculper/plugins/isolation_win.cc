// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Windows half of `isolation.h`: an AppContainer.
//
// Windows confines a process at *creation* time and not from inside it, which shapes everything in
// this file. There is no `apply_isolation` for the running process (a process cannot enter a
// container); there is a container prepared by the parent, handed to `CreateProcessW` through a
// `PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES` attribute, together with the ACLs that make exactly
// the policy's paths reachable.
//
// Four decisions:
//
//  * **No capabilities means no network.** An AppContainer without `internetClient` cannot open a
//    socket - the same answer the seccomp filter gives on Linux, from a different mechanism. The
//    plugin protocol runs over two inherited pipes, so nothing is lost.
//
//  * **The ACLs are the policy.** An AppContainer starts with access to nothing: not even the
//    directory its own executable sits in. So the parent grants, per path, `FILE_GENERIC_READ` or
//    `FILE_GENERIC_ALL` to the container's SID - inheriting, so the contents are covered - and
//    `FILE_TRAVERSE` on every ancestor on the way there. Granting is *additive*: the existing DACL is
//    read, one ACE is added, the result written back. Replacing the DACL would take permissions away
//    from the user, which is a bug that outlives the program that caused it.
//
//  * **Everything is resolved at run time.** `CreateAppContainerProfile`, `SetNamedSecurityInfoW`,
//    `SetEntriesInAclA` and friends are looked up with `GetProcAddress`. That keeps the binary
//    startable on a Windows without the API (the refusal names the missing export), and it keeps
//    `userenv.lib`/`advapi32.lib` out of every build that links the core - including the cross build.
//
//  * **The profile outlives the plugin.** `Sculper.PluginHost` is registered once and reused. A
//    profile deleted while a plugin still runs is a race, and registering one per start is a registry
//    write per start.
//
// What is *not* here and is named as open: a per-plugin profile (every plugin shares one container,
// so they can read each other's scratch files), and the file-picker broker that a plugin would need
// to ask the user for a path.

#include "isolation.h"

#if defined(_WIN32)

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <aclapi.h>

#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

namespace sculper::plugins {
namespace {

constexpr wchar_t kProfileName[] = L"Sculper.PluginHost";
constexpr wchar_t kProfileDisplay[] = L"Sculper plugin host";
constexpr wchar_t kProfileDescription[] = L"Runs Sculper plugins without access to the user's files";

// The few Win32 entry points this file needs, all optional at load time. Their declarations live in
// <userenv.h> and <aclapi.h>; resolving them here is what keeps the import libraries out of the build.
using CreateAppContainerProfileFn = HRESULT(WINAPI*)(PCWSTR, PCWSTR, PCWSTR, void*, DWORD, PSID*);
using DeriveAppContainerSidFn = HRESULT(WINAPI*)(PCWSTR, PSID*);
using FreeSidFn = PVOID(WINAPI*)(PSID);
using GetNamedSecurityInfoWFn = DWORD(WINAPI*)(LPWSTR, SE_OBJECT_TYPE, SECURITY_INFORMATION, PSID*,
                                               PSID*, PACL*, PACL*, PSECURITY_DESCRIPTOR*);
using SetNamedSecurityInfoWFn = DWORD(WINAPI*)(LPWSTR, SE_OBJECT_TYPE, SECURITY_INFORMATION, PSID,
                                               PSID, PACL, PACL);
using SetEntriesInAclAFn = DWORD(WINAPI*)(ULONG, PEXPLICIT_ACCESSA, PACL, PACL*);

/// `GetProcAddress` returns `FARPROC`, and casting that straight to the real signature is a warning
/// (`-Wcast-function-type-mismatch`) on a good compiler. Copying the bits is the portable way to say
/// "the export really is this function" without pretending the compiler cannot tell.
template <typename Function>
Function lookup(HMODULE module, const char* name) {
  Function resolved = nullptr;
  const FARPROC raw = module != nullptr ? ::GetProcAddress(module, name) : nullptr;
  static_assert(sizeof(resolved) == sizeof(raw), "a function pointer and FARPROC have the same size");
  std::memcpy(&resolved, &raw, sizeof(resolved));
  return resolved;
}

struct Api {
  HMODULE userenv = nullptr;
  HMODULE advapi = nullptr;
  CreateAppContainerProfileFn create_profile = nullptr;
  DeriveAppContainerSidFn derive_sid = nullptr;
  FreeSidFn free_sid = nullptr;
  GetNamedSecurityInfoWFn get_dacl = nullptr;
  SetNamedSecurityInfoWFn set_dacl = nullptr;
  SetEntriesInAclAFn set_entries = nullptr;

  /// Loaded once; a missing export stays null, so the caller can name what is missing.
  static Api& get() {
    static Api api = [] {
      Api loaded;
      loaded.userenv = ::LoadLibraryW(L"userenv.dll");
      loaded.advapi = ::LoadLibraryW(L"advapi32.dll");
      loaded.create_profile = lookup<CreateAppContainerProfileFn>(loaded.userenv, "CreateAppContainerProfile");
      loaded.derive_sid = lookup<DeriveAppContainerSidFn>(loaded.userenv, "DeriveAppContainerSidFromAppContainerName");
      loaded.free_sid = lookup<FreeSidFn>(loaded.advapi, "FreeSid");
      loaded.get_dacl = lookup<GetNamedSecurityInfoWFn>(loaded.advapi, "GetNamedSecurityInfoW");
      loaded.set_dacl = lookup<SetNamedSecurityInfoWFn>(loaded.advapi, "SetNamedSecurityInfoW");
      loaded.set_entries = lookup<SetEntriesInAclAFn>(loaded.advapi, "SetEntriesInAclA");
      return loaded;
    }();
    return api;
  }

  bool usable() const {
    return create_profile != nullptr && derive_sid != nullptr && free_sid != nullptr &&
           get_dacl != nullptr && set_dacl != nullptr && set_entries != nullptr;
  }
};

struct Container {
  PSID sid = nullptr;
  SECURITY_CAPABILITIES capabilities{};
};

std::wstring widen(const std::string& text) {
  if (text.empty()) return std::wstring();
  const int needed = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  if (needed <= 0) return std::wstring();
  std::wstring wide(static_cast<std::size_t>(needed), L'\0');
  ::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), needed);
  return wide;
}

/// Adds one ACE for `sid` to the DACL of `path`, keeping whatever is already there.
bool grant(PSID sid, const std::wstring& path, DWORD access, bool inherit, std::string* error) {
  Api& api = Api::get();
  PACL existing = nullptr;
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  const DWORD read = api.get_dacl(const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                  nullptr, nullptr, &existing, nullptr, &descriptor);
  if (read != ERROR_SUCCESS) {
    if (error != nullptr) *error = "GetNamedSecurityInfoW failed on this path: " + std::to_string(read);
    return false;
  }
  EXPLICIT_ACCESSA entry{};
  entry.grfAccessPermissions = access;
  entry.grfAccessMode = GRANT_ACCESS;
  entry.grfInheritance = inherit ? (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE) : NO_INHERITANCE;
  entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
  entry.Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;  // an AppContainer is neither a user nor a group
  entry.Trustee.ptstrName = static_cast<LPSTR>(sid);

  PACL merged = nullptr;
  const DWORD built = api.set_entries(1, &entry, existing, &merged);
  if (built != ERROR_SUCCESS) {
    if (descriptor != nullptr) ::LocalFree(descriptor);
    if (error != nullptr) *error = "SetEntriesInAcl failed: " + std::to_string(built);
    return false;
  }
  const DWORD written = api.set_dacl(const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                     nullptr, nullptr, merged, nullptr);
  ::LocalFree(merged);
  if (descriptor != nullptr) ::LocalFree(descriptor);
  if (written != ERROR_SUCCESS) {
    if (error != nullptr) *error = "SetNamedSecurityInfoW failed: " + std::to_string(written);
    return false;
  }
  return true;
}

/// Every directory from `path` up to the drive root, so the container can walk to it at all.
std::vector<std::wstring> ancestors(const std::wstring& path) {
  std::vector<std::wstring> result;
  std::wstring current = path;
  for (;;) {
    const std::size_t slash = current.find_last_of(L"\\/");
    if (slash == std::wstring::npos || slash == 0) break;
    current = current.substr(0, slash);
    if (current.size() == 2 && current[1] == L':') break;  // "C:" needs no ACE
    result.push_back(current);
    if (current.size() <= 3) break;  // "C:\"
  }
  return result;
}

}  // namespace

bool isolation_available() { return Api::get().usable(); }

std::string isolation_mechanism() {
  if (!Api::get().usable()) {
    return "none (the AppContainer functions are missing on this Windows)";
  }
  return "appcontainer Sculper.PluginHost (no capabilities: no sockets, files only where granted)";
}

bool apply_isolation(const SandboxPolicy& policy, IsolationReport* report) {
  IsolationReport local;
  IsolationReport& out = report != nullptr ? *report : local;
  out = IsolationReport{};
  out.mechanism = isolation_mechanism();
  if (!policy.asks_for_anything()) {
    out.ok = true;
    return true;
  }
  // Deliberate: a process cannot enter a container. The transport attaches one at creation time, and
  // this function refuses rather than describing an isolation that is not in force.
  out.error =
      "an AppContainer is attached when the process is created; a running process cannot enter one";
  return false;
}

void* isolation_prepare_container(const SandboxPolicy& policy, std::string* error) {
  if (error != nullptr) error->clear();
  Api& api = Api::get();
  if (!api.usable()) {
    if (error != nullptr) *error = isolation_mechanism();
    return nullptr;
  }

  PSID sid = nullptr;
  HRESULT status = api.create_profile(kProfileName, kProfileDisplay, kProfileDescription, nullptr, 0, &sid);
  if (status == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
    status = api.derive_sid(kProfileName, &sid);
  }
  if (FAILED(status) || sid == nullptr) {
    if (error != nullptr) {
      *error = "could not create the AppContainer profile: error " + std::to_string(static_cast<long>(status));
    }
    return nullptr;
  }

  auto* container = new Container();
  container->sid = sid;
  container->capabilities.AppContainerSid = sid;
  container->capabilities.Capabilities = nullptr;  // no internetClient: no sockets
  container->capabilities.CapabilityCount = 0;
  container->capabilities.Reserved = 0;

  for (const std::string& path : policy.read_only_paths) {
    const std::wstring wide = widen(path);
    if (wide.empty()) continue;
    if (!grant(sid, wide, FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, true, error)) {
      isolation_release_container(container);
      return nullptr;
    }
    for (const std::wstring& parent : ancestors(wide)) {
      // A missing ancestor is not fatal: the path may itself be a file whose parent is a drive root.
      std::string ignored;
      grant(sid, parent, FILE_TRAVERSE | FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, false, &ignored);
    }
  }
  for (const std::string& path : policy.read_write_paths) {
    const std::wstring wide = widen(path);
    if (wide.empty()) continue;
    if (!grant(sid, wide, FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE, true,
              error)) {
      isolation_release_container(container);
      return nullptr;
    }
    for (const std::wstring& parent : ancestors(wide)) {
      std::string ignored;
      grant(sid, parent, FILE_TRAVERSE | FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, false, &ignored);
    }
  }
  return container;
}

bool isolation_attach_container(void* container, void* attribute_list, std::string* error) {
  if (container == nullptr) {
    if (error != nullptr) *error = "no container to attach";
    return false;
  }
  auto* prepared = static_cast<Container*>(container);
  const BOOL added = ::UpdateProcThreadAttribute(
      static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attribute_list), 0,
      PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, &prepared->capabilities,
      sizeof(prepared->capabilities), nullptr, nullptr);
  if (added == FALSE) {
    if (error != nullptr) {
      *error = "UpdateProcThreadAttribute(SECURITY_CAPABILITIES) failed: error " +
               std::to_string(::GetLastError());
    }
    return false;
  }
  return true;
}

void isolation_release_container(void* container) {
  if (container == nullptr) return;
  auto* prepared = static_cast<Container*>(container);
  if (prepared->sid != nullptr && Api::get().free_sid != nullptr) {
    Api::get().free_sid(prepared->sid);
  }
  delete prepared;
}

}  // namespace sculper::plugins

#endif  // defined(_WIN32)
