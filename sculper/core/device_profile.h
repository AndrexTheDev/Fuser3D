// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Device profile and capability policy.
//
// Purpose: decide, before the first frame and without asking the GPU again, which parts of the
// renderer a machine may use and which quality target it should aim for. The hardware lab in
// docs/04 §5.1 defines three tiers (T0 integrated graphics on 8 GB, T1 entry GPU on 16 GB,
// T2 mid-range on 32 GB); this file turns that table into code so the classification cannot
// drift away from the documentation without a test noticing.
//
// Design decisions:
//
//  * No OS calls, no graphics API calls, no allocation. The adapter fills a DeviceProfile from
//    whatever the platform offers (DXGI, Vulkan enumeration, sysfs, IOKit) and this header
//    classifies it. That is why the classification is testable on a CI machine with no GPU.
//
//  * Conservative feature gating. A driver reporting `has_mesh_shaders` on integrated graphics
//    is telling the truth about the API and lying about the experience: task/mesh shaders on
//    an iGPU spend more time in the scheduler than in the work. Mesh shaders therefore require
//    T1 or better, raytracing requires T2 *and* hardware support, and neither is ever inferred
//    from the API version alone.
//
//  * Safe mode is a first-class outcome, not an error path. A machine that only has OpenGL, a
//    device with less VRAM than one frame of the default scene, or a driver on the known-bad
//    list gets a policy that works rather than a dialog that blames the user.
//
//  * Battery is a policy input, not a hidden default. docs/04 §4.5 asks for a 30 Hz target on
//    the weakest devices and on battery; the target lives in the policy so the governor, the
//    overlay and the benchmark report the same number.

#pragma once

#include <cstdint>
#include <string>

namespace sculper::core {

/// Who made the device. Vendors are not tiers - an Intel Arc is not an Intel UHD - but the
/// vendor decides which driver quirks to apply later.
enum class DeviceVendor : std::uint8_t { Unknown, Intel, Amd, Nvidia, Apple, Microsoft };

/// Hardware tier from docs/04 §5.1. Order matters: comparisons are used for feature gating.
enum class DeviceTier : std::uint8_t { T0 = 0, T1 = 1, T2 = 2 };

/// What the adapter observed. Every field has a value that means "unknown" and is treated
/// pessimistically; a profile built from nothing classifies as T0 and enables nothing.
struct DeviceProfile {
  DeviceVendor vendor = DeviceVendor::Unknown;
  bool integrated = true;        ///< shares memory with the CPU
  std::uint32_t vram_mb = 0;     ///< budget the RHI will respect, not the marketing number
  std::uint32_t system_ram_mb = 0;
  std::uint32_t logical_cores = 0;

  bool supports_vulkan = false;
  bool supports_d3d12 = false;
  bool supports_opengl = false;

  bool has_bindless = false;
  bool has_mesh_shaders = false;
  bool has_ray_tracing = false;
  bool has_timestamp_queries = false;

  bool driver_known_buggy = false;  ///< from the vendor quirk table, filled by the adapter
  bool on_battery = false;
};

/// The decisions the renderer and the UI need. Plain data, no pointers, copyable.
struct DevicePolicy {
  DeviceTier tier = DeviceTier::T0;
  bool safe_mode = false;        ///< only the guaranteed path: no bindless, no compute-heavy passes
  bool use_bindless = false;
  bool use_mesh_shaders = false;
  bool use_ray_tracing = false;
  int max_taa_samples = 4;       ///< upper bound the governor may choose
  std::uint32_t vram_budget_mb = 0;  ///< what the residency manager may allocate
  double frame_target_ms = 16.6; ///< 60 Hz, or 33.3 in the 30 Hz modes
  std::string reason;            ///< one line for the performance overlay
};

/// Classify a profile. Deterministic and pure: same input, same policy, no globals.
DevicePolicy classify(const DeviceProfile& profile);

/// Short name for logs and the overlay ("T0", "T1", "T2").
const char* tier_name(DeviceTier tier);

/// Short vendor name ("Intel", "AMD", "NVIDIA", "Apple", "Microsoft", "unknown").
const char* vendor_name(DeviceVendor vendor);

}  // namespace sculper::core
