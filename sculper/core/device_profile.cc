// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Classification rules. The thresholds are the hardware-lab table from docs/04 §5.1; changing
// one of them means changing the documentation and the test matrix in the same commit.

#include "../core/device_profile.h"

#include <algorithm>

namespace sculper::core {
namespace {

// 12 GB is the smallest machine the contract promises to run; below that even the default scene
// competes with the operating system for memory.
constexpr std::uint32_t kMinSystemRamMb = 12u * 1024u;
// 24 GB is where "mid-range desktop" starts (docs/04 §5.1, T2 = 32 GB with headroom).
constexpr std::uint32_t kDesktopRamMb = 24u * 1024u;
// 8 GB of dedicated memory is the boundary between entry and mid-range GPUs.
constexpr std::uint32_t kMidRangeVramMb = 8u * 1024u;
// Less than this cannot hold the default scene's textures, whatever the tier says.
constexpr std::uint32_t kMinVramMb = 512u;

// 60 Hz target, and the 30 Hz target docs/04 §4.5 asks for on the weakest devices and on
// battery. Both are budgets for the governor, not promises to the user.
constexpr double kTarget60HzMs = 1000.0 / 60.0;
constexpr double kTarget30HzMs = 1000.0 / 30.0;

DeviceTier tier_from(const DeviceProfile& profile) {
  // Integrated graphics are T0 regardless of the numbers: they share bandwidth with the CPU,
  // and the bandwidth is what limits them, not the shader count.
  const bool weak = profile.integrated || profile.vram_mb < kMidRangeVramMb / 2 ||
                    profile.system_ram_mb < kMinSystemRamMb;
  if (weak) {
    return DeviceTier::T0;
  }
  if (profile.vram_mb < kMidRangeVramMb || profile.system_ram_mb < kDesktopRamMb) {
    return DeviceTier::T1;
  }
  return DeviceTier::T2;
}

}  // namespace

const char* tier_name(DeviceTier tier) {
  switch (tier) {
    case DeviceTier::T0: return "T0";
    case DeviceTier::T1: return "T1";
    case DeviceTier::T2: return "T2";
  }
  return "?";
}

const char* vendor_name(DeviceVendor vendor) {
  switch (vendor) {
    case DeviceVendor::Intel: return "Intel";
    case DeviceVendor::Amd: return "AMD";
    case DeviceVendor::Nvidia: return "NVIDIA";
    case DeviceVendor::Apple: return "Apple";
    case DeviceVendor::Microsoft: return "Microsoft";
    case DeviceVendor::Unknown: return "unknown";
  }
  return "unknown";
}

DevicePolicy classify(const DeviceProfile& profile) {
  DevicePolicy policy;
  policy.tier = tier_from(profile);

  // Safe mode: anything that cannot run the modern path at all. OpenGL-only machines, devices
  // too small for one frame, and drivers on the quirk list. This is a supported configuration,
  // so it gets a working policy instead of a warning dialog.
  const bool modern_api = profile.supports_vulkan || profile.supports_d3d12;
  const bool too_small = profile.vram_mb < kMinVramMb;
  policy.safe_mode = !modern_api || too_small || profile.driver_known_buggy;

  if (!policy.safe_mode) {
    // Bindless descriptors are a bandwidth optimisation; they pay off from entry level up.
    policy.use_bindless = profile.has_bindless && policy.tier != DeviceTier::T0;
    // Mesh shaders on integrated graphics spend more time in the scheduler than in the work.
    policy.use_mesh_shaders = profile.has_mesh_shaders && policy.tier != DeviceTier::T0;
    // Hardware raytracing is a T2 feature. On anything weaker the denoiser costs more than the
    // raytracing saves, which is a fact about the hardware, not a conservative guess.
    policy.use_ray_tracing =
        profile.has_ray_tracing && policy.tier == DeviceTier::T2;
  }

  // TAA samples: the governor's ladder tops out at 8; a T0 device gets half of that so the
  // ladder cannot pick a level it cannot afford.
  policy.max_taa_samples = policy.tier == DeviceTier::T0 ? 4 : 8;

  // Leave the driver a slice: the residency manager must not allocate to the last megabyte.
  policy.vram_budget_mb = profile.vram_mb > 256u ? profile.vram_mb - 256u : profile.vram_mb;

  // Battery and the weakest tier both move the target to 30 Hz (docs/04 §4.5). Everything else
  // aims at 60.
  const bool relaxed = profile.on_battery || (policy.tier == DeviceTier::T0 &&
                                              (profile.integrated || too_small));
  policy.frame_target_ms = relaxed ? kTarget30HzMs : kTarget60HzMs;

  // The overlay shows the policy and why it looks like this ("Stufe + Grund", docs/04 §4.5).
  std::string reason = std::string(vendor_name(profile.vendor)) + " " + tier_name(policy.tier);
  if (policy.safe_mode) {
    reason += " safe mode (";
    if (!modern_api) {
      reason += "no Vulkan/D3D12";
    } else if (too_small) {
      reason += "VRAM below 512 MB";
    } else {
      reason += "known driver bug";
    }
    reason += ")";
  } else {
    reason += policy.use_ray_tracing ? " raytracing" : (policy.use_mesh_shaders ? " mesh" : "");
  }
  reason += profile.on_battery ? ", on battery" : "";
  policy.reason = std::move(reason);
  return policy;
}

}  // namespace sculper::core
