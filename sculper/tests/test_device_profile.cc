// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the device classifier. The profiles are the machines from docs/04 §5.1, because a
// rule that classifies the lab hardware differently than the documentation says is a rule that
// is already wrong. Run: make -C sculper/tests test

#include "../core/device_profile.h"

#include <cmath>
#include <cstdio>
#include <string>

using sculper::core::DevicePolicy;
using sculper::core::DeviceProfile;
using sculper::core::DeviceTier;
using sculper::core::DeviceVendor;
using sculper::core::classify;
using sculper::core::tier_name;
using sculper::core::vendor_name;

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool condition, const std::string& what, int line) {
  ++g_checks;
  if (!condition) {
    ++g_failures;
    std::printf("  FAIL (line %d): %s\n", line, what.c_str());
  }
}

void check_near(double actual, double expected, double tolerance,
                const std::string& what, int line) {
  ++g_checks;
  if (std::fabs(actual - expected) > tolerance) {
    ++g_failures;
    std::printf("  FAIL (line %d): %s (got %.4f, expected %.4f +/- %.4f)\n",
                line, what.c_str(), actual, expected, tolerance);
  }
}

#define CHECK(cond) check((cond), #cond, __LINE__)
#define CHECK_NEAR(a, b, t) check_near((a), (b), (t), #a " ~ " #b, __LINE__)

// The hardware lab, filled the way the DXGI/Vulkan adapter would fill it.
DeviceProfile uhd620() {
  DeviceProfile profile;
  profile.vendor = DeviceVendor::Intel;
  profile.integrated = true;
  profile.vram_mb = 2048;
  profile.system_ram_mb = 8192;
  profile.logical_cores = 8;
  profile.supports_d3d12 = true;
  profile.supports_vulkan = true;
  profile.supports_opengl = true;
  profile.has_bindless = true;
  profile.has_mesh_shaders = false;
  profile.has_timestamp_queries = true;
  return profile;
}

DeviceProfile iris_xe() {
  DeviceProfile profile = uhd620();
  profile.vram_mb = 4096;
  profile.system_ram_mb = 16384;
  profile.has_mesh_shaders = true;  // the driver does report it
  return profile;
}

DeviceProfile gtx1650() {
  DeviceProfile profile;
  profile.vendor = DeviceVendor::Nvidia;
  profile.integrated = false;
  profile.vram_mb = 4096;
  profile.system_ram_mb = 16384;
  profile.logical_cores = 6;
  profile.supports_d3d12 = true;
  profile.supports_vulkan = true;
  profile.has_bindless = true;
  profile.has_mesh_shaders = true;
  profile.has_timestamp_queries = true;
  return profile;
}

DeviceProfile rtx3060() {
  DeviceProfile profile = gtx1650();
  profile.vram_mb = 12288;
  profile.system_ram_mb = 32768;
  profile.logical_cores = 12;
  profile.has_ray_tracing = true;
  return profile;
}

void test_lab_machines_classify_like_the_documentation() {
  std::printf("lab machines match docs/04 §5.1\n");
  CHECK(classify(uhd620()).tier == DeviceTier::T0);
  CHECK(classify(iris_xe()).tier == DeviceTier::T0);   // T0-b stays T0: shared memory
  CHECK(classify(gtx1650()).tier == DeviceTier::T1);
  CHECK(classify(rtx3060()).tier == DeviceTier::T2);
}

void test_integrated_graphics_stay_t0_whatever_memory_they_report() {
  std::printf("integrated graphics stay T0\n");
  DeviceProfile profile = iris_xe();
  profile.vram_mb = 16384;      // a driver reporting shared memory as its own
  profile.system_ram_mb = 32768;
  CHECK(classify(profile).tier == DeviceTier::T0);
}

void test_mesh_shaders_are_not_enabled_on_integrated_graphics() {
  std::printf("mesh shaders require T1\n");
  CHECK(classify(iris_xe()).use_mesh_shaders == false);
  CHECK(classify(gtx1650()).use_mesh_shaders == true);
}

void test_raytracing_requires_t2_and_hardware() {
  std::printf("raytracing requires T2 and hardware\n");
  CHECK(classify(rtx3060()).use_ray_tracing == true);

  DeviceProfile entry = gtx1650();
  entry.has_ray_tracing = true;   // e.g. an RTX 2050 that reports the capability
  CHECK(classify(entry).use_ray_tracing == false);
}

void test_opengl_only_machines_get_safe_mode() {
  std::printf("OpenGL-only is safe mode, not an error\n");
  DeviceProfile legacy;
  legacy.vendor = DeviceVendor::Intel;
  legacy.integrated = true;
  legacy.vram_mb = 1024;
  legacy.system_ram_mb = 8192;
  legacy.supports_opengl = true;
  const DevicePolicy policy = classify(legacy);
  CHECK(policy.safe_mode);
  CHECK(!policy.use_bindless);
  CHECK(!policy.use_mesh_shaders);
  CHECK(policy.reason.find("safe mode") != std::string::npos);
}

void test_tiny_memory_is_safe_mode_and_keeps_its_budget() {
  std::printf("less than 512 MB cannot run the modern path\n");
  DeviceProfile tiny = gtx1650();
  tiny.vram_mb = 256;
  const DevicePolicy policy = classify(tiny);
  CHECK(policy.safe_mode);
  CHECK(policy.vram_budget_mb == 256u);   // no negative budget, no silent clamp to zero
  CHECK(policy.reason.find("512") != std::string::npos);
}

void test_known_driver_bugs_force_safe_mode() {
  std::printf("quirk list wins over capability\n");
  DeviceProfile profile = rtx3060();
  profile.driver_known_buggy = true;
  const DevicePolicy policy = classify(profile);
  CHECK(policy.safe_mode);
  CHECK(!policy.use_ray_tracing);
  CHECK(policy.reason.find("driver") != std::string::npos);
  // The tier is still reported: the overlay should say "T2, safe mode", not "T0".
  CHECK(policy.tier == DeviceTier::T2);
}

void test_battery_moves_the_target_to_thirty_hertz() {
  std::printf("battery and weakest tier target 30 Hz\n");
  CHECK_NEAR(classify(rtx3060()).frame_target_ms, 16.6667, 0.001);
  DeviceProfile laptop = rtx3060();
  laptop.on_battery = true;
  CHECK_NEAR(classify(laptop).frame_target_ms, 33.3333, 0.001);
  CHECK_NEAR(classify(uhd620()).frame_target_ms, 33.3333, 0.001);
  CHECK(classify(laptop).reason.find("battery") != std::string::npos);
}

void test_the_memory_budget_leaves_a_slice_to_the_driver() {
  std::printf("residency budget keeps 256 MB back\n");
  CHECK(classify(rtx3060()).vram_budget_mb == 12288u - 256u);
  CHECK(classify(uhd620()).vram_budget_mb == 2048u - 256u);
}

void test_taa_ceiling_matches_the_tier() {
  std::printf("T0 caps TAA at half the ladder\n");
  CHECK(classify(uhd620()).max_taa_samples == 4);
  CHECK(classify(gtx1650()).max_taa_samples == 8);
  CHECK(classify(rtx3060()).max_taa_samples == 8);
}

void test_an_empty_profile_is_pessimistic_not_optimistic() {
  std::printf("unknown hardware enables nothing\n");
  const DevicePolicy policy = classify(DeviceProfile{});
  CHECK(policy.tier == DeviceTier::T0);
  CHECK(policy.safe_mode);
  CHECK(!policy.use_bindless);
  CHECK(!policy.use_mesh_shaders);
  CHECK(!policy.use_ray_tracing);
  CHECK(policy.vram_budget_mb == 0u);
}

void test_classification_is_deterministic() {
  std::printf("same profile, same policy\n");
  const DevicePolicy first = classify(rtx3060());
  const DevicePolicy second = classify(rtx3060());
  CHECK(first.tier == second.tier);
  CHECK(first.frame_target_ms == second.frame_target_ms);
  CHECK(first.reason == second.reason);
}

void test_names_are_stable_strings() {
  std::printf("names for logs and the overlay\n");
  CHECK(std::string(tier_name(DeviceTier::T0)) == "T0");
  CHECK(std::string(tier_name(DeviceTier::T2)) == "T2");
  CHECK(std::string(vendor_name(DeviceVendor::Nvidia)) == "NVIDIA");
  CHECK(std::string(vendor_name(DeviceVendor::Amd)) == "AMD");
  CHECK(std::string(vendor_name(DeviceVendor::Unknown)) == "unknown");
}

}  // namespace

int main() {
  test_lab_machines_classify_like_the_documentation();
  test_integrated_graphics_stay_t0_whatever_memory_they_report();
  test_mesh_shaders_are_not_enabled_on_integrated_graphics();
  test_raytracing_requires_t2_and_hardware();
  test_opengl_only_machines_get_safe_mode();
  test_tiny_memory_is_safe_mode_and_keeps_its_budget();
  test_known_driver_bugs_force_safe_mode();
  test_battery_moves_the_target_to_thirty_hertz();
  test_the_memory_budget_leaves_a_slice_to_the_driver();
  test_taa_ceiling_matches_the_tier();
  test_an_empty_profile_is_pessimistic_not_optimistic();
  test_classification_is_deterministic();
  test_names_are_stable_strings();

  std::printf("\ndevice profile: %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
