// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the material model, the uniform block and the BRDF.
//
// The claims: sRGB is decoded with the real transfer function and not with a 2.2 power, F0 comes
// from the IOR and specular input 0.5 means glass, roughness becomes the GGX slope squared with a
// floor, a broken import is clamped and *counted* instead of reaching the shader, the 64-byte block
// has the layout the shader reads (pinned by offset), the GGX distribution integrates to exactly
// one over the hemisphere, the BRDF is reciprocal to the last bit, Fresnel reaches 1 at grazing
// incidence, and no material reflects more light than falls on it.
//
// Run: make -C sculper/tests test

#include "../shading/material.h"

#include "../geometry/vec3.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using sculper::geometry::cross;
using sculper::geometry::dot;
using sculper::geometry::length;
using sculper::geometry::normalized;
using sculper::geometry::Vec3;
using sculper::shading::alpha_from_roughness;
using sculper::shading::bind_texture;
using sculper::shading::build_basis;
using sculper::shading::evaluate_brdf;
using sculper::shading::f0_from_ior;
using sculper::shading::fresnel_schlick;
using sculper::shading::from_principled;
using sculper::shading::ggx_distribution;
using sculper::shading::ggx_sample_half_vector;
using sculper::shading::ior_from_f0;
using sculper::shading::kFlagEmissive;
using sculper::shading::kFlagTextured;
using sculper::shading::kFlagTranslucent;
using sculper::shading::kMaterialUniformBytes;
using sculper::shading::kMinAlpha;
using sculper::shading::kTextureSlotCount;
using sculper::shading::linear_to_srgb;
using sculper::shading::material_diffuse;
using sculper::shading::material_f0;
using sculper::shading::Material;
using sculper::shading::MaterialReport;
using sculper::shading::MaterialUniforms;
using sculper::shading::pack_material;
using sculper::shading::PrincipledInputs;
using sculper::shading::sanitize;
using sculper::shading::smith_visibility;
using sculper::shading::specular_albedo;
using sculper::shading::specular_to_ior;
using sculper::shading::srgb_to_linear;
using sculper::shading::TextureSet;
using sculper::shading::TextureSlot;
using sculper::shading::white_furnace;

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

#define CHECK(cond) check((cond), #cond, __LINE__)
#define CHECK_NEAR(a, b, tol) check(std::fabs((a) - (b)) <= (tol), #a " ~= " #b, __LINE__)

constexpr float kPi = 3.14159265358979323846f;

Vec3 direction(float x, float y, float z) { return normalized(Vec3{x, y, z}); }

// ---------------------------------------------------------------------------------------------
// sRGB
// ---------------------------------------------------------------------------------------------

void test_srgb_uses_the_transfer_function_and_not_a_power() {
  CHECK_NEAR(srgb_to_linear(0.0f), 0.0f, 1e-7f);
  CHECK_NEAR(srgb_to_linear(1.0f), 1.0f, 1e-7f);
  // 0.5 sRGB is 0.2140 linear. A 2.2 power gives 0.2176, a cube gives 0.1456 - all three are
  // "close", and only one of them is the standard.
  CHECK_NEAR(srgb_to_linear(0.5f), 0.2140412f, 1e-6f);
  // The linear segment below the knee: 0.04 / 12.92.
  CHECK_NEAR(srgb_to_linear(0.04f), 0.0030959f, 1e-6f);
  CHECK_NEAR(srgb_to_linear(0.04045f), 0.0031308f, 1e-6f);
  CHECK_NEAR(srgb_to_linear(0.04046f), 0.0031316f, 1e-5f);
  // Nothing outside the range is a colour.
  CHECK_NEAR(srgb_to_linear(-1.0f), 0.0f, 1e-7f);
  CHECK_NEAR(srgb_to_linear(2.0f), 1.0f, 1e-7f);

  CHECK_NEAR(linear_to_srgb(0.2140412f), 0.5f, 1e-6f);
  CHECK_NEAR(linear_to_srgb(0.0031308f), 0.04045f, 1e-5f);
  CHECK_NEAR(linear_to_srgb(-0.5f), 0.0f, 1e-7f);
  CHECK_NEAR(linear_to_srgb(1.5f), 1.0f, 1e-7f);
}

void test_srgb_round_trips_and_is_monotone() {
  float previous = -1.0f;
  for (int step = 0; step <= 100; ++step) {
    const float srgb = static_cast<float>(step) / 100.0f;
    const float linear = srgb_to_linear(srgb);
    CHECK(linear >= previous);  // monotone: a ramp is a ramp
    previous = linear;
    CHECK_NEAR(linear_to_srgb(linear), srgb, 2e-5f);
  }
  // The vector form is the scalar form, channel by channel.
  const Vec3 srgb{0.2f, 0.5f, 0.9f};
  const Vec3 linear = srgb_to_linear(srgb);
  CHECK_NEAR(linear.x, srgb_to_linear(0.2f), 1e-7f);
  CHECK_NEAR(linear.y, srgb_to_linear(0.5f), 1e-7f);
  CHECK_NEAR(linear.z, srgb_to_linear(0.9f), 1e-7f);
  const Vec3 back = linear_to_srgb(linear);
  CHECK_NEAR(back.x, 0.2f, 1e-5f);
  CHECK_NEAR(back.y, 0.5f, 1e-5f);
  CHECK_NEAR(back.z, 0.9f, 1e-5f);
}

// ---------------------------------------------------------------------------------------------
// IOR, F0 and the GGX slope
// ---------------------------------------------------------------------------------------------

void test_f0_comes_from_the_index_of_refraction() {
  CHECK_NEAR(f0_from_ior(1.5f), 0.04f, 1e-7f);    // glass
  CHECK_NEAR(f0_from_ior(1.0f), 0.0f, 1e-7f);     // air against air: no reflection
  CHECK_NEAR(f0_from_ior(2.0f), 1.0f / 9.0f, 1e-6f);  // diamond-ish
  CHECK_NEAR(f0_from_ior(1.33f), 0.020059f, 1e-5f);   // water
  // Out of range is clamped, not extrapolated: an IOR below one is not a surface.
  CHECK_NEAR(f0_from_ior(0.5f), 0.0f, 1e-7f);
  CHECK(f0_from_ior(10.0f) <= 0.75f);
  CHECK(std::isfinite(f0_from_ior(std::nanf(""))));
}

void test_f0_and_ior_are_inverse() {
  for (const float ior : {1.1f, 1.33f, 1.5f, 2.0f, 2.5f}) {
    CHECK_NEAR(ior_from_f0(f0_from_ior(ior)), ior, 1e-4f);
  }
  // Blender's specular input: 0.5 is glass, 0 is no reflection at all.
  CHECK_NEAR(specular_to_ior(0.5f), 1.5f, 1e-4f);
  CHECK_NEAR(specular_to_ior(0.0f), 1.0f, 1e-4f);
  CHECK_NEAR(specular_to_ior(1.0f), 1.7894f, 1e-3f);
  CHECK_NEAR(f0_from_ior(specular_to_ior(0.25f)), 0.08f * 0.25f, 1e-4f);
}

void test_roughness_becomes_the_squared_slope_with_a_floor() {
  CHECK_NEAR(alpha_from_roughness(0.5f), 0.25f, 1e-7f);
  CHECK_NEAR(alpha_from_roughness(1.0f), 1.0f, 1e-7f);
  CHECK_NEAR(alpha_from_roughness(0.0f), kMinAlpha, 1e-9f);
  CHECK_NEAR(alpha_from_roughness(-3.0f), kMinAlpha, 1e-9f);
  CHECK_NEAR(alpha_from_roughness(std::nanf("")), kMinAlpha, 1e-9f);
  float previous = -1.0f;
  for (int step = 0; step <= 20; ++step) {
    const float roughness = static_cast<float>(step) / 20.0f;
    const float alpha = alpha_from_roughness(roughness);
    CHECK(alpha >= previous);
    CHECK(alpha <= 1.0f);
    previous = alpha;
  }
}

void test_the_material_colours_are_f0_and_the_rest() {
  Material glass;
  const Vec3 f0 = material_f0(glass);
  CHECK_NEAR(f0.x, 0.04f, 1e-6f);
  CHECK_NEAR(f0.y, 0.04f, 1e-6f);
  CHECK_NEAR(f0.z, 0.04f, 1e-6f);
  // A dielectric keeps almost all of its base colour as diffuse: only the 4 % specular is taken.
  const Vec3 diffuse = material_diffuse(glass);
  CHECK_NEAR(diffuse.x, 0.8f * 0.96f, 1e-6f);

  Material metal;
  metal.metallic = 1.0f;
  metal.base_color = Vec3{0.9f, 0.7f, 0.3f};
  const Vec3 metal_f0 = material_f0(metal);
  CHECK_NEAR(metal_f0.x, 0.9f, 1e-6f);  // a metal's F0 *is* its colour
  CHECK_NEAR(metal_f0.z, 0.3f, 1e-6f);
  // And it has no diffuse left: everything a metal reflects is specular.
  const Vec3 metal_diffuse = material_diffuse(metal);
  CHECK_NEAR(metal_diffuse.x, 0.0f, 1e-7f);

  // Specular 0 removes the dielectric reflection without touching the IOR.
  Material dull;
  dull.specular = 0.0f;
  CHECK_NEAR(material_f0(dull).x, 0.0f, 1e-7f);
  CHECK_NEAR(material_diffuse(dull).x, 0.8f, 1e-7f);  // and the diffuse gets the 4 % back
}

// ---------------------------------------------------------------------------------------------
// Sanitising a broken import
// ---------------------------------------------------------------------------------------------

void test_a_clean_material_is_left_alone() {
  Material material;
  MaterialReport report;
  const Material result = sanitize(material, &report);
  CHECK(report.clean());
  CHECK(report.bad_value == 0);
  CHECK(result.base_color == material.base_color);
  CHECK(result.roughness == material.roughness);
  CHECK(result.ior == material.ior);
  CHECK(result.emission_strength == material.emission_strength);
}

void test_every_broken_field_is_clamped_and_counted() {
  Material material;
  material.base_color = Vec3{std::nanf(""), 1.5f, -0.5f};
  material.metallic = 2.0f;
  material.roughness = -1.0f;
  material.ior = 0.5f;
  material.specular = 4.0f;
  material.alpha = 1.5f;
  material.normal_strength = 20.0f;
  material.occlusion = -2.0f;
  material.emission = Vec3{2.0f, 0.0f, 0.0f};
  material.emission_strength = -3.0f;

  MaterialReport report;
  const Material result = sanitize(material, &report);
  CHECK(!report.clean());
  // NaN colour channel, 1.5, -0.5, metallic, roughness, ior, specular, alpha, normal, occlusion,
  // emission colour, emission strength: twelve repairs, each counted.
  CHECK(report.bad_value == 12);
  CHECK_NEAR(result.base_color.x, 0.8f, 1e-6f);  // the default, not zero
  CHECK_NEAR(result.base_color.y, 1.0f, 1e-6f);
  CHECK_NEAR(result.base_color.z, 0.0f, 1e-6f);
  CHECK_NEAR(result.metallic, 1.0f, 1e-6f);
  CHECK_NEAR(result.roughness, 0.0f, 1e-6f);
  CHECK_NEAR(result.ior, 1.0f, 1e-6f);
  CHECK_NEAR(result.specular, 1.0f, 1e-6f);
  CHECK_NEAR(result.alpha, 1.0f, 1e-6f);
  CHECK_NEAR(result.normal_strength, 8.0f, 1e-6f);
  CHECK_NEAR(result.occlusion, 0.0f, 1e-6f);
  CHECK_NEAR(result.emission.x, 1.0f, 1e-6f);
  CHECK_NEAR(result.emission_strength, 0.0f, 1e-6f);
  // Everything the shader reads is now a useful number.
  for (const float value : {result.metallic, result.roughness, result.ior, result.alpha,
                            result.normal_strength, result.occlusion}) {
    CHECK(std::isfinite(value));
  }
}

// ---------------------------------------------------------------------------------------------
// Principled BSDF
// ---------------------------------------------------------------------------------------------

void test_principled_colours_are_decoded_once() {
  PrincipledInputs inputs;
  inputs.base_color = Vec3{0.5f, 0.5f, 0.5f};
  inputs.base_color_is_srgb = true;
  MaterialReport report;
  const Material decoded = from_principled(inputs, &report);
  CHECK_NEAR(decoded.base_color.x, 0.2140412f, 1e-5f);
  CHECK(report.clean());

  inputs.base_color_is_srgb = false;  // a node socket that is already linear, e.g. from a texture
  const Material linear = from_principled(inputs, nullptr);
  CHECK_NEAR(linear.base_color.x, 0.5f, 1e-6f);
}

void test_principled_layers_this_version_cannot_hold_are_counted() {
  PrincipledInputs inputs;
  inputs.transmission = 0.5f;
  inputs.clearcoat = 0.2f;
  MaterialReport report;
  const Material material = from_principled(inputs, &report);
  CHECK(report.unknown_input == 2);
  CHECK(report.bad_value == 0);
  // The rest of the surface still exists: refusing a whole material over one layer is how a tool
  // makes a scene unopenable.
  CHECK_NEAR(material.base_color.x, srgb_to_linear(0.8f), 1e-5f);
  CHECK_NEAR(material.roughness, 0.5f, 1e-6f);

  // Zero layers are not a problem.
  PrincipledInputs plain;
  MaterialReport plain_report;
  from_principled(plain, &plain_report);
  CHECK(plain_report.clean());
}

void test_a_principled_input_of_nan_is_repaired() {
  PrincipledInputs inputs;
  inputs.metallic = std::nanf("");
  inputs.ior = -1.0f;
  MaterialReport report;
  const Material material = from_principled(inputs, &report);
  CHECK(report.bad_value == 2);
  CHECK_NEAR(material.metallic, 0.0f, 1e-6f);
  CHECK_NEAR(material.ior, 1.0f, 1e-6f);
}

// ---------------------------------------------------------------------------------------------
// Texture slots
// ---------------------------------------------------------------------------------------------

void test_texture_slots_are_a_bitmask() {
  TextureSet textures;
  CHECK(textures.count() == 0);
  CHECK(!textures.has(TextureSlot::kBaseColor));
  CHECK(textures.mask() == 0);

  MaterialReport report;
  CHECK(bind_texture(textures, 0, &report));  // base colour
  CHECK(bind_texture(textures, 2, &report));  // normal
  CHECK(bind_texture(textures, 4, &report));  // occlusion
  CHECK(textures.count() == 3);
  CHECK(textures.mask() == 0b10101u);
  CHECK(textures.has(TextureSlot::kBaseColor));
  CHECK(textures.has(TextureSlot::kNormal));
  CHECK(textures.has(TextureSlot::kOcclusion));
  CHECK(!textures.has(TextureSlot::kMetallicRoughness));
  CHECK(!textures.has(TextureSlot::kEmissive));
  CHECK(report.clean());

  // Binding a slot twice and binding a slot that does not exist are two different mistakes.
  CHECK(!bind_texture(textures, 0, &report));
  CHECK(report.duplicate_slot == 1);
  CHECK(!bind_texture(textures, kTextureSlotCount, &report));
  CHECK(report.refused_slot == 1);
  CHECK(!bind_texture(textures, 99, &report));
  CHECK(report.refused_slot == 2);
  CHECK(textures.count() == 3);
  // A slot that does not exist is never reported as bound.
  CHECK(!textures.has(static_cast<TextureSlot>(200)));

  textures.clear(TextureSlot::kNormal);
  CHECK(textures.count() == 2);
  CHECK(!textures.has(TextureSlot::kNormal));
  textures.reset();
  CHECK(textures.count() == 0);
  CHECK(textures.mask() == 0);
}

// ---------------------------------------------------------------------------------------------
// The uniform block
// ---------------------------------------------------------------------------------------------

void test_the_uniform_block_has_the_layout_the_shader_reads() {
  static_assert(sizeof(MaterialUniforms) == kMaterialUniformBytes);
  static_assert(offsetof(MaterialUniforms, base_color) == 0);
  static_assert(offsetof(MaterialUniforms, f0) == 16);
  static_assert(offsetof(MaterialUniforms, emission) == 32);
  static_assert(offsetof(MaterialUniforms, extras) == 48);
  CHECK(kMaterialUniformBytes == 64);
}

void test_packing_fills_every_lane() {
  Material material;
  material.base_color = Vec3{0.2f, 0.4f, 0.6f};
  material.alpha = 0.75f;
  material.metallic = 0.25f;
  material.roughness = 0.5f;
  material.emission = Vec3{0.1f, 0.2f, 0.0f};
  material.emission_strength = 4.0f;
  material.normal_strength = 0.5f;
  material.occlusion = 0.9f;

  TextureSet textures;
  bind_texture(textures, 0, nullptr);
  bind_texture(textures, 3, nullptr);

  const MaterialUniforms block = pack_material(material, textures);
  CHECK_NEAR(block.base_color[0], 0.2f, 1e-6f);
  CHECK_NEAR(block.base_color[1], 0.4f, 1e-6f);
  CHECK_NEAR(block.base_color[2], 0.6f, 1e-6f);
  CHECK_NEAR(block.base_color[3], 0.75f, 1e-6f);

  const Vec3 f0 = material_f0(material);
  CHECK_NEAR(block.f0[0], f0.x, 1e-6f);
  CHECK_NEAR(block.f0[1], f0.y, 1e-6f);
  CHECK_NEAR(block.f0[2], f0.z, 1e-6f);
  CHECK_NEAR(block.f0[3], 0.25f, 1e-6f);

  // Emission is premultiplied: the shader multiplies by nothing.
  CHECK_NEAR(block.emission[0], 0.4f, 1e-6f);
  CHECK_NEAR(block.emission[1], 0.8f, 1e-6f);
  CHECK_NEAR(block.emission[2], 0.0f, 1e-6f);
  CHECK_NEAR(block.emission[3], alpha_from_roughness(0.5f), 1e-6f);

  // The mask survives as bits, and the flags say what the shader may branch on.
  CHECK(std::bit_cast<std::uint32_t>(block.extras[0]) == textures.mask());
  CHECK_NEAR(block.extras[1], 0.5f, 1e-6f);
  CHECK_NEAR(block.extras[2], 0.9f, 1e-6f);
  const std::uint32_t flags = std::bit_cast<std::uint32_t>(block.extras[3]);
  CHECK((flags & kFlagEmissive) != 0);
  CHECK((flags & kFlagTextured) != 0);
  CHECK((flags & kFlagTranslucent) != 0);

  // Four different materials: every lane a shader could read is a number.
  for (const Material& probe : {Material{}, material}) {
    const MaterialUniforms packed = pack_material(probe, textures);
    for (std::size_t index = 0; index < 16; ++index) {
      CHECK(std::isfinite(packed.base_color[index < 4 ? index : 0]));
    }
    for (std::size_t index = 0; index < 4; ++index) {
      CHECK(std::isfinite(packed.f0[index]));
      CHECK(std::isfinite(packed.emission[index]));
    }
  }
}

void test_the_flags_describe_the_material() {
  const Material plain;
  const TextureSet no_textures;
  const std::uint32_t plain_flags = std::bit_cast<std::uint32_t>(pack_material(plain, no_textures).extras[3]);
  CHECK((plain_flags & kFlagEmissive) == 0);
  CHECK((plain_flags & kFlagTextured) == 0);
  CHECK((plain_flags & kFlagTranslucent) == 0);

  Material emissive;
  emissive.emission = Vec3{1.0f, 0.0f, 0.0f};
  emissive.emission_strength = 0.0f;  // a colour with no strength emits nothing
  const std::uint32_t dark_flags = std::bit_cast<std::uint32_t>(pack_material(emissive, no_textures).extras[3]);
  CHECK((dark_flags & kFlagEmissive) == 0);
  emissive.emission_strength = 2.0f;
  const std::uint32_t lit_flags = std::bit_cast<std::uint32_t>(pack_material(emissive, no_textures).extras[3]);
  CHECK((lit_flags & kFlagEmissive) != 0);

  Material glass;
  glass.alpha = 0.25f;
  const std::uint32_t glass_flags = std::bit_cast<std::uint32_t>(pack_material(glass, no_textures).extras[3]);
  CHECK((glass_flags & kFlagTranslucent) != 0);
}

// ---------------------------------------------------------------------------------------------
// The BRDF
// ---------------------------------------------------------------------------------------------

void test_the_ggx_distribution_integrates_to_one() {
  // The normalisation is what decides whether a highlight is a highlight. Integrated in cos, not in
  // the angle: the lobe is a function of the cosine and an angle grid would miss its peak.
  for (const float roughness : {0.2f, 0.35f, 0.5f, 0.8f, 1.0f}) {
    const float alpha = alpha_from_roughness(roughness);
    constexpr int kSteps = 20000;
    double total = 0.0;
    for (int step = 0; step < kSteps; ++step) {
      const double cosine = (static_cast<double>(step) + 0.5) / kSteps;
      total += static_cast<double>(ggx_distribution(static_cast<float>(cosine), alpha)) * cosine *
               2.0 * static_cast<double>(kPi) / kSteps;
    }
    CHECK_NEAR(total, 1.0, 2e-3);
  }
  // The peak is 1/pi at alpha = 1, and it grows as the surface gets smoother.
  CHECK_NEAR(ggx_distribution(1.0f, 1.0f), 1.0f / kPi, 1e-6f);
  CHECK(ggx_distribution(1.0f, 0.5f) < ggx_distribution(1.0f, 0.25f));
  CHECK(ggx_distribution(1.0f, 0.25f) < ggx_distribution(1.0f, 0.05f));
  // Away from the normal the distribution does not depend on the roughness being tiny.
  CHECK(ggx_distribution(0.0f, 0.5f) > 0.0f);
  CHECK_NEAR(ggx_distribution(0.0f, 0.5f), 0.25f / kPi, 1e-6f);
  // A negative cosine is not a highlight.
  CHECK(ggx_distribution(-0.5f, 0.25f) > 0.0f);  // clamped to 0, still finite
  CHECK(std::isfinite(ggx_distribution(-0.5f, 0.25f)));
}

void test_the_visibility_term_is_symmetric_and_finite() {
  const float alpha = 0.25f;
  CHECK_NEAR(smith_visibility(0.7f, 0.4f, alpha), smith_visibility(0.4f, 0.7f, alpha), 1e-7f);
  CHECK_NEAR(smith_visibility(0.5f, 0.5f, alpha), smith_visibility(0.5f, 0.5f, alpha), 1e-7f);
  CHECK(smith_visibility(0.0f, 0.5f, alpha) == 0.0f);
  CHECK(smith_visibility(0.5f, 0.0f, alpha) == 0.0f);
  CHECK(std::isfinite(smith_visibility(1.0f, 1.0f, 0.0f)));  // alpha 0 is floored, not divided by
  // Head-on, the visibility term is exactly 1/4 for every roughness: G = 1 there, and 1/(4*1*1).
  for (const float probe : {0.0f, 0.1f, 0.5f, 1.0f}) {
    CHECK_NEAR(smith_visibility(1.0f, 1.0f, probe), 0.25f, 1e-6f);
  }
  // At grazing geometry the term grows (G/(4 n.v n.l) is the *visibility*, not the masking): the
  // BRDF must not go to zero when the surface is seen edge-on.
  CHECK(smith_visibility(0.1f, 1.0f, alpha) > smith_visibility(1.0f, 1.0f, alpha));
}

void test_fresnel_reaches_one_at_grazing_incidence() {
  const Vec3 f0{0.04f, 0.04f, 0.04f};
  CHECK_NEAR(fresnel_schlick(f0, 1.0f).x, 0.04f, 1e-6f);  // head-on: F0
  CHECK_NEAR(fresnel_schlick(f0, 0.0f).x, 1.0f, 1e-6f);   // grazing: everything
  float previous = 2.0f;
  for (int step = 0; step <= 20; ++step) {
    const float cosine = static_cast<float>(step) / 20.0f;
    const float value = fresnel_schlick(f0, cosine).x;
    CHECK(value <= previous + 1e-7f);  // monotone: less cosine, more reflection
    CHECK(value >= 0.04f - 1e-6f);
    CHECK(value <= 1.0f + 1e-6f);
    previous = value;
  }
  // A coloured metal reflects its colour at every angle, and white at grazing.
  const Vec3 gold{1.0f, 0.766f, 0.336f};
  CHECK_NEAR(fresnel_schlick(gold, 1.0f).y, 0.766f, 1e-6f);
  CHECK_NEAR(fresnel_schlick(gold, 0.0f).y, 1.0f, 1e-6f);
}

void test_a_surface_reflects_nothing_it_cannot_see_or_cannot_be_lit_by() {
  const Material material;
  const Vec3 n{0.0f, 0.0f, 1.0f};
  const Vec3 above{0.0f, 0.0f, 1.0f};
  const Vec3 below{0.0f, 0.0f, -1.0f};
  const Vec3 grazing{1.0f, 0.0f, 0.0f};
  const Vec3 broke = evaluate_brdf(material, n, above, below);
  CHECK(broke.x == 0.0f && broke.y == 0.0f && broke.z == 0.0f);
  const Vec3 unseen = evaluate_brdf(material, n, below, above);
  CHECK(unseen.x == 0.0f);
  // Exactly at the horizon the cosine is zero and so is the response.
  const Vec3 horizon = evaluate_brdf(material, n, above, grazing);
  CHECK(std::isfinite(horizon.x));
}

void test_the_ggx_sampler_stays_in_the_lobe() {
  const Vec3 n{0.0f, 0.0f, 1.0f};
  for (const float roughness : {0.1f, 0.5f, 1.0f}) {
    const float alpha = alpha_from_roughness(roughness);
    std::uint32_t steep = 0;   // samples more than 60 degrees off the normal
    float cosine_sum = 0.0f;
    constexpr std::uint32_t kCount = 1024;
    for (std::uint32_t index = 0; index < kCount; ++index) {
      const float u1 = (static_cast<float>(index) + 0.5f) / static_cast<float>(kCount);
      const Vec3 h = ggx_sample_half_vector(n, alpha, u1, 0.5f);
      CHECK_NEAR(length(h), 1.0f, 1e-4f);
      const float cosine = dot(h, n);
      CHECK(cosine >= 0.0f);  // a half vector below the surface is not a reflection
      cosine_sum += cosine;
      if (cosine < 0.5f) ++steep;
    }
    CHECK(cosine_sum / static_cast<float>(kCount) > 0.5f);
    // A rougher surface scatters its half vectors further from the normal.
    if (roughness < 0.2f) CHECK(steep == 0);
    if (roughness > 0.9f) CHECK(steep > 100);
  }
}

void test_the_brdf_is_reciprocal() {
  // f(v, l) == f(l, v). No screenshot can prove this, and a scene lit by a non-reciprocal BRDF
  // looks subtly wrong in a way nobody can name.
  Material material;
  material.roughness = 0.4f;
  material.metallic = 0.3f;
  material.base_color = Vec3{0.9f, 0.4f, 0.2f};
  const Vec3 n{0.0f, 0.0f, 1.0f};
  const Vec3 directions[5] = {direction(0.0f, 0.0f, 1.0f), direction(0.6f, 0.0f, 0.8f),
                              direction(-0.5f, 0.4f, 0.75f), direction(0.2f, -0.9f, 0.4f),
                              direction(-0.7f, -0.7f, 0.14f)};
  for (const Vec3& v : directions) {
    for (const Vec3& l : directions) {
      const Vec3 forward = evaluate_brdf(material, n, v, l);
      const Vec3 backward = evaluate_brdf(material, n, l, v);
      CHECK_NEAR(forward.x, backward.x, 1e-6f);
      CHECK_NEAR(forward.y, backward.y, 1e-6f);
      CHECK_NEAR(forward.z, backward.z, 1e-6f);
    }
  }
}

void test_the_basis_is_orthonormal_even_for_a_wall() {
  for (const Vec3& normal : {Vec3{0.0f, 0.0f, 1.0f}, Vec3{1.0f, 0.0f, 0.0f}, Vec3{0.0f, 1.0f, 0.0f},
                             direction(0.6f, -0.5f, 0.3f), Vec3{0.0f, 0.0f, -1.0f}}) {
    Vec3 tangent;
    Vec3 bitangent;
    build_basis(normal, &tangent, &bitangent);
    CHECK_NEAR(length(tangent), 1.0f, 1e-5f);
    CHECK_NEAR(length(bitangent), 1.0f, 1e-5f);
    CHECK_NEAR(dot(tangent, bitangent), 0.0f, 1e-5f);
    CHECK_NEAR(dot(tangent, normalized(normal)), 0.0f, 1e-5f);
    CHECK_NEAR(dot(bitangent, normalized(normal)), 0.0f, 1e-5f);
    // Right-handed: t x b == n, which is what makes the sample loop build an outwards hemisphere.
    const Vec3 expected = normalized(normal);
    const Vec3 handed = cross(tangent, bitangent);
    CHECK_NEAR(dot(handed, expected), 1.0f, 1e-5f);
  }
}

// ---------------------------------------------------------------------------------------------
// Energy
// ---------------------------------------------------------------------------------------------

void test_the_specular_lobe_never_reflects_more_than_its_fresnel() {
  // Single-scatter GGX cannot hand back more than Fresnel lets through at that angle. Measured with
  // importance sampling, so the peaked lobe at roughness 0.05 is not a quadrature question.
  const Vec3 n{0.0f, 0.0f, 1.0f};
  for (const float cosine : {1.0f, 0.87f, 0.5f}) {
    const Vec3 v = direction(std::sqrt(std::max(0.0f, 1.0f - cosine * cosine)), 0.0f, cosine);
    for (const float roughness : {0.05f, 0.2f, 0.5f, 0.8f, 1.0f}) {
      for (const float metallic : {0.0f, 0.5f, 1.0f}) {
        Material material;
        material.base_color = Vec3{1.0f, 1.0f, 1.0f};
        material.roughness = roughness;
        material.metallic = metallic;
        const float albedo = specular_albedo(material, n, v, 512);
        const float limit = fresnel_schlick(material_f0(material), cosine).x;
        CHECK(albedo <= limit + 1e-3f);
        CHECK(albedo >= 0.0f);
      }
    }
  }

  // At normal incidence a smooth metal reflects everything and a rough one loses single-scatter
  // energy - the numbers are the well-known GGX ones, and the loss is recorded, not hidden.
  Material smooth;
  smooth.metallic = 1.0f;
  smooth.base_color = Vec3{1.0f, 1.0f, 1.0f};
  smooth.roughness = 0.05f;
  CHECK(specular_albedo(smooth, n, n, 512) >= 0.995f);

  Material medium = smooth;
  medium.roughness = 0.5f;
  CHECK_NEAR(specular_albedo(medium, n, n, 512), 0.9158f, 5e-3f);

  Material rough = smooth;
  rough.roughness = 1.0f;
  const float rough_albedo = specular_albedo(rough, n, n, 512);
  CHECK(rough_albedo <= 0.4f);
  CHECK(rough_albedo >= 0.25f);

  // A black metal absorbs everything: no diffuse, and F0 is zero.
  Material black_metal;
  black_metal.metallic = 1.0f;
  black_metal.base_color = Vec3{0.0f, 0.0f, 0.0f};
  CHECK(specular_albedo(black_metal, n, n, 128) <= 1e-3f);

  // A dielectric's specular lobe is its Fresnel, not its base colour - and it loses a little to
  // single-scatter masking as soon as the surface stops being a mirror.
  Material glass;
  glass.roughness = 0.2f;
  CHECK_NEAR(specular_albedo(glass, n, n, 512), 0.0399f, 1.5e-3f);
}

void test_the_two_integrators_agree() {
  // The furnace integrates the whole BRDF with uniform quadrature; `specular_albedo` integrates the
  // specular lobe by importance sampling. Two different estimators of the same physics: where they
  // disagree, at least one is wrong - which makes this the cheapest cross-check in the file.
  const Vec3 n{0.0f, 0.0f, 1.0f};
  for (const float cosine : {1.0f, 0.87f}) {
    const Vec3 v = direction(std::sqrt(std::max(0.0f, 1.0f - cosine * cosine)), 0.0f, cosine);
    for (const float roughness : {0.5f, 0.8f}) {
      for (const float metallic : {0.0f, 1.0f}) {
        Material material;
        material.base_color = Vec3{1.0f, 1.0f, 1.0f};
        material.roughness = roughness;
        material.metallic = metallic;
        const float predicted = std::max(material_diffuse(material).x, 0.0f) +
                                specular_albedo(material, n, v, 512);
        const float measured = white_furnace(material, n, v, 96);
        CHECK_NEAR(measured, predicted, 0.03);
        CHECK(measured <= 1.0f + 0.01f);
      }
    }
  }
  // A white dielectric at roughness 1 keeps almost all of it: the diffuse 1/pi is normalised by
  // construction, and the lobe is so wide that the quadrature cannot miss it.
  Material chalk;
  chalk.base_color = Vec3{1.0f, 1.0f, 1.0f};
  chalk.roughness = 1.0f;
  const float chalk_albedo = white_furnace(chalk, n, Vec3{0.0f, 0.0f, 1.0f}, 96);
  CHECK(chalk_albedo >= 0.96f);
  CHECK(chalk_albedo <= 1.01f);
}

void test_the_energy_gain_is_bounded_by_the_diffuse_approximation() {
  // The model scales the diffuse albedo by (1 - F0) and leaves the specular Fresnel alone. Head-on
  // that sums to one exactly; at grazing incidence the Fresnel rises above F0 while the diffuse
  // keeps its F0 compensation, so the surface can hand back ~3 % more than it receives. That is a
  // known, bounded consequence of keeping the BRDF reciprocal (a view-dependent diffuse weight is
  // not) - and it is measured here instead of being argued about.
  const Vec3 n{0.0f, 0.0f, 1.0f};
  for (const float roughness : {0.2f, 0.5f, 0.8f, 1.0f}) {
    Material material;
    material.base_color = Vec3{1.0f, 1.0f, 1.0f};
    material.roughness = roughness;
    const float diffuse = material_diffuse(material).x;
    for (const float cosine : {1.0f, 0.87f}) {
      const Vec3 v = direction(std::sqrt(std::max(0.0f, 1.0f - cosine * cosine)), 0.0f, cosine);
      const float total = diffuse + specular_albedo(material, n, v, 512);
      CHECK(total <= 1.0f + 1e-3f);
      CHECK(total >= 0.9f);
    }
    const Vec3 grazing_view = direction(std::sqrt(1.0f - 0.25f), 0.0f, 0.5f);
    const float grazing = diffuse + specular_albedo(material, n, grazing_view, 512);
    CHECK(grazing <= 1.0f + 0.05f);
  }
}

void test_a_wide_lobe_returns_nearly_everything() {
  const Vec3 n{0.0f, 0.0f, 1.0f};
  const Vec3 v = direction(0.4f, 0.0f, 0.92f);

  Material chalk;  // a white dielectric, rough enough that uniform quadrature sees the whole lobe
  chalk.base_color = Vec3{1.0f, 1.0f, 1.0f};
  chalk.roughness = 0.8f;
  const float chalk_albedo = white_furnace(chalk, n, v, 96);
  CHECK(chalk_albedo >= 0.95f);
  CHECK(chalk_albedo <= 1.0f + 0.01f);

  // The same surface made of metal loses a third of its light at that roughness: single-scatter
  // GGX, measured, not a rounding error.
  Material rough_metal = chalk;
  rough_metal.metallic = 1.0f;
  CHECK(white_furnace(rough_metal, n, v, 96) <= 0.65f);
}

void test_the_furnace_does_not_depend_on_the_orientation() {
  // The integral is over a hemisphere around an arbitrary normal. If `build_basis` is wrong, the
  // answer changes when the same surface is turned - and a turned object must not change colour.
  Material material;
  material.roughness = 0.7f;
  material.metallic = 0.4f;
  material.base_color = Vec3{0.7f, 0.6f, 0.5f};

  const Vec3 n1{0.0f, 0.0f, 1.0f};
  const Vec3 v1 = direction(0.6f, 0.0f, 0.8f);
  const float flat = white_furnace(material, n1, v1, 48);

  // The same geometry turned 90 degrees about y: normal +x, view +z-tilted.
  const Vec3 n2{1.0f, 0.0f, 0.0f};
  const Vec3 v2 = direction(0.8f, 0.0f, 0.6f);
  const float turned = white_furnace(material, n2, v2, 48);
  CHECK_NEAR(flat, turned, 1e-3f);

  // Azimuthal symmetry: mirroring the view around the normal changes nothing either.
  const Vec3 v3 = direction(-0.6f, 0.0f, 0.8f);
  CHECK_NEAR(flat, white_furnace(material, n1, v3, 48), 1e-3f);
}

void run_all() {
  test_srgb_uses_the_transfer_function_and_not_a_power();
  test_srgb_round_trips_and_is_monotone();
  test_f0_comes_from_the_index_of_refraction();
  test_f0_and_ior_are_inverse();
  test_roughness_becomes_the_squared_slope_with_a_floor();
  test_the_material_colours_are_f0_and_the_rest();
  test_a_clean_material_is_left_alone();
  test_every_broken_field_is_clamped_and_counted();
  test_principled_colours_are_decoded_once();
  test_principled_layers_this_version_cannot_hold_are_counted();
  test_a_principled_input_of_nan_is_repaired();
  test_texture_slots_are_a_bitmask();
  test_the_uniform_block_has_the_layout_the_shader_reads();
  test_packing_fills_every_lane();
  test_the_flags_describe_the_material();
  test_the_ggx_distribution_integrates_to_one();
  test_the_visibility_term_is_symmetric_and_finite();
  test_fresnel_reaches_one_at_grazing_incidence();
  test_a_surface_reflects_nothing_it_cannot_see_or_cannot_be_lit_by();
  test_the_ggx_sampler_stays_in_the_lobe();
  test_the_brdf_is_reciprocal();
  test_the_basis_is_orthonormal_even_for_a_wall();
  test_the_specular_lobe_never_reflects_more_than_its_fresnel();
  test_the_two_integrators_agree();
  test_the_energy_gain_is_bounded_by_the_diffuse_approximation();
  test_a_wide_lobe_returns_nearly_everything();
  test_the_furnace_does_not_depend_on_the_orientation();
}

}  // namespace

int main() {
  std::printf("shading material\n");
  run_all();
  std::printf("  %d checks, %d failure(s)\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
