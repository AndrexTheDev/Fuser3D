// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "material.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace sculper::shading {
namespace {

constexpr float kPi = 3.14159265358979323846f;

/// A value the shader can use: finite and inside [low, high]. Counts the repair.
float clamped(float value, float fallback, float low, float high, MaterialReport* report) {
  if (!std::isfinite(value)) {
    if (report != nullptr) ++report->bad_value;
    return fallback;
  }
  if (value < low) {
    if (report != nullptr) ++report->bad_value;
    return low;
  }
  if (value > high) {
    if (report != nullptr) ++report->bad_value;
    return high;
  }
  return value;
}

/// The same for a colour: each channel clamps into [0, 1], a channel that is not a number becomes
/// the fallback's channel.
Vec3 clamped_color(const Vec3& value, const Vec3& fallback, MaterialReport* report) {
  Vec3 result;
  result.x = clamped(value.x, fallback.x, 0.0f, 1.0f, report);
  result.y = clamped(value.y, fallback.y, 0.0f, 1.0f, report);
  result.z = clamped(value.z, fallback.z, 0.0f, 1.0f, report);
  return result;
}

}  // namespace

float srgb_to_linear(float srgb) {
  if (!(srgb > 0.0f)) return 0.0f;
  if (srgb >= 1.0f) return 1.0f;
  if (srgb <= 0.04045f) return srgb / 12.92f;
  // The exponent is 2.4, not 2.2 and not 3: the whole reason this function exists is that the
  // approximation is visibly wrong in the shadows.
  return std::pow((srgb + 0.055f) / 1.055f, 2.4f);
}

float linear_to_srgb(float linear) {
  if (!(linear > 0.0f)) return 0.0f;
  if (linear >= 1.0f) return 1.0f;
  if (linear <= 0.0031308f) return linear * 12.92f;
  return 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
}

Vec3 srgb_to_linear(const Vec3& srgb) {
  return Vec3{srgb_to_linear(srgb.x), srgb_to_linear(srgb.y), srgb_to_linear(srgb.z)};
}

Vec3 linear_to_srgb(const Vec3& linear) {
  return Vec3{linear_to_srgb(linear.x), linear_to_srgb(linear.y), linear_to_srgb(linear.z)};
}

float f0_from_ior(float ior) {
  if (!std::isfinite(ior)) return 0.04f;
  const float n = std::min(std::max(ior, 1.0f), 4.0f);
  const float ratio = (n - 1.0f) / (n + 1.0f);
  return ratio * ratio;
}

float ior_from_f0(float f0) {
  if (!std::isfinite(f0)) return 1.5f;
  const float clamped_f0 = std::min(std::max(f0, 0.0f), 0.99f);
  const float root = std::sqrt(clamped_f0);
  return (1.0f + root) / (1.0f - root);
}

float specular_to_ior(float specular) {
  if (!std::isfinite(specular)) return 1.5f;
  const float clamped_specular = std::min(std::max(specular, 0.0f), 1.0f);
  return ior_from_f0(0.08f * clamped_specular);
}

float alpha_from_roughness(float roughness) {
  if (!std::isfinite(roughness) || !(roughness > 0.0f)) return kMinAlpha;
  const float clamped_roughness = std::min(roughness, 1.0f);
  return std::max(clamped_roughness * clamped_roughness, kMinAlpha);
}

Vec3 material_f0(const Material& material) {
  // The dielectric reflectance is scaled by the specular input: 0.5 (the default) means "the IOR
  // decides", anything else scales F0 up or down without changing the IOR itself. At the default
  // IOR of 1.5 this is exactly Blender's `0.08 * specular`.
  const float scale = std::min(std::max(material.specular, 0.0f), 1.0f) / 0.5f;
  const float f0_dielectric = std::min(f0_from_ior(material.ior) * scale, 1.0f);
  const float metallic = std::min(std::max(material.metallic, 0.0f), 1.0f);
  Vec3 result;
  result.x = f0_dielectric + (material.base_color.x - f0_dielectric) * metallic;
  result.y = f0_dielectric + (material.base_color.y - f0_dielectric) * metallic;
  result.z = f0_dielectric + (material.base_color.z - f0_dielectric) * metallic;
  return result;
}

Vec3 material_diffuse(const Material& material) {
  const float metallic = std::min(std::max(material.metallic, 0.0f), 1.0f);
  const Vec3 f0 = material_f0(material);
  Vec3 result;
  result.x = material.base_color.x * (1.0f - metallic) * (1.0f - f0.x);
  result.y = material.base_color.y * (1.0f - metallic) * (1.0f - f0.y);
  result.z = material.base_color.z * (1.0f - metallic) * (1.0f - f0.z);
  return result;
}

Material sanitize(const Material& material, MaterialReport* report) {
  Material result;
  result.base_color = clamped_color(material.base_color, Material{}.base_color, report);
  result.metallic = clamped(material.metallic, 0.0f, 0.0f, 1.0f, report);
  result.roughness = clamped(material.roughness, 0.5f, 0.0f, 1.0f, report);
  result.ior = clamped(material.ior, 1.5f, kMinIor, kMaxIor, report);
  result.specular = clamped(material.specular, 0.5f, 0.0f, 1.0f, report);
  result.alpha = clamped(material.alpha, 1.0f, 0.0f, 1.0f, report);
  result.normal_strength = clamped(material.normal_strength, 1.0f, 0.0f, 8.0f, report);
  result.occlusion = clamped(material.occlusion, 1.0f, 0.0f, 1.0f, report);
  result.emission = clamped_color(material.emission, Vec3{}, report);
  // Emission is light, not a colour: it may exceed one (an emitter shines), so it has its own,
  // generous range.
  result.emission_strength =
      clamped(material.emission_strength, 1.0f, 0.0f, 1000.0f, report);
  return result;
}

Material from_principled(const PrincipledInputs& inputs, MaterialReport* report) {
  Material material;
  material.base_color = inputs.base_color_is_srgb ? srgb_to_linear(inputs.base_color)
                                                  : inputs.base_color;
  material.metallic = inputs.metallic;
  material.roughness = inputs.roughness;
  material.ior = inputs.ior;
  material.specular = inputs.specular;
  material.alpha = inputs.alpha;
  material.emission = inputs.base_color_is_srgb ? srgb_to_linear(inputs.emission) : inputs.emission;
  material.emission_strength = inputs.emission_strength;

  if (report != nullptr) {
    // One counter per layer, not per value: a file with transmission and clearcoat is one file this
    // version cannot draw faithfully, and that is what the number should say.
    const float layers[4] = {inputs.transmission, inputs.clearcoat, inputs.sheen, inputs.subsurface};
    for (const float layer : layers) {
      if (std::isfinite(layer) && layer > 0.0f) ++report->unknown_input;
    }
  }
  return sanitize(material, report);
}

bool bind_texture(TextureSet& textures, std::uint32_t slot_index, MaterialReport* report) {
  if (slot_index >= kTextureSlotCount) {
    if (report != nullptr) ++report->refused_slot;
    return false;
  }
  if (!textures.set(static_cast<TextureSlot>(slot_index))) {
    if (report != nullptr) ++report->duplicate_slot;
    return false;
  }
  return true;
}

MaterialUniforms pack_material(const Material& material, const TextureSet& textures) {
  MaterialUniforms uniforms{};
  uniforms.base_color[0] = material.base_color.x;
  uniforms.base_color[1] = material.base_color.y;
  uniforms.base_color[2] = material.base_color.z;
  uniforms.base_color[3] = material.alpha;

  const Vec3 f0 = material_f0(material);
  uniforms.f0[0] = f0.x;
  uniforms.f0[1] = f0.y;
  uniforms.f0[2] = f0.z;
  uniforms.f0[3] = material.metallic;

  uniforms.emission[0] = material.emission.x * material.emission_strength;
  uniforms.emission[1] = material.emission.y * material.emission_strength;
  uniforms.emission[2] = material.emission.z * material.emission_strength;
  uniforms.emission[3] = alpha_from_roughness(material.roughness);

  // The texture mask is an integer in a float lane: that is what a uniform block does, and it is
  // copied bit for bit (`bit_cast`, not a float conversion) because 2^-149 is not a mask.
  uniforms.extras[0] = std::bit_cast<float>(textures.mask());
  uniforms.extras[1] = material.normal_strength;
  uniforms.extras[2] = material.occlusion;

  std::uint32_t flags = 0;
  const float emission_sum = material.emission.x + material.emission.y + material.emission.z;
  if (emission_sum > 0.0f && material.emission_strength > 0.0f) flags |= kFlagEmissive;
  if (textures.count() > 0) flags |= kFlagTextured;
  if (material.alpha < 1.0f) flags |= kFlagTranslucent;
  uniforms.extras[3] = std::bit_cast<float>(flags);
  return uniforms;
}

float ggx_distribution(float n_dot_h, float alpha) {
  const float cosine = std::min(std::max(n_dot_h, 0.0f), 1.0f);
  const float a = std::max(alpha, kMinAlpha);
  const float a2 = a * a;
  const float denominator = cosine * cosine * (a2 - 1.0f) + 1.0f;
  return a2 / (kPi * denominator * denominator);
}

float smith_visibility(float n_dot_v, float n_dot_l, float alpha) {
  const float nv = std::min(std::max(n_dot_v, 0.0f), 1.0f);
  const float nl = std::min(std::max(n_dot_l, 0.0f), 1.0f);
  if (nv <= 0.0f || nl <= 0.0f) return 0.0f;
  const float a = std::max(alpha, kMinAlpha);
  const float a2 = a * a;
  const float gv = nl * std::sqrt(nv * nv * (1.0f - a2) + a2);
  const float gl = nv * std::sqrt(nl * nl * (1.0f - a2) + a2);
  return 0.5f / std::max(gv + gl, 1e-12f);
}

Vec3 fresnel_schlick(const Vec3& f0, float cos_theta) {
  const float cosine = std::min(std::max(cos_theta, 0.0f), 1.0f);
  const float one_minus = 1.0f - cosine;
  // (1 - cos)^5, written out: a loop or a pow() here would be both slower and less exact.
  const float squared = one_minus * one_minus;
  const float remaining = squared * squared * one_minus;
  return Vec3{f0.x + (1.0f - f0.x) * remaining, f0.y + (1.0f - f0.y) * remaining,
              f0.z + (1.0f - f0.z) * remaining};
}

void build_basis(const Vec3& n, Vec3* tangent, Vec3* bitangent) {
  const Vec3 unit = sculper::geometry::normalized(n);
  // The "up" axis that is least aligned with the normal: taking z unconditionally degenerates for a
  // wall, and a degenerate basis turns a hemisphere integral into a line.
  const Vec3 helper = std::fabs(unit.z) < 0.9f ? Vec3{0.0f, 0.0f, 1.0f} : Vec3{1.0f, 0.0f, 0.0f};
  const Vec3 t = sculper::geometry::normalized(sculper::geometry::cross(helper, unit));
  const Vec3 b = sculper::geometry::cross(unit, t);
  if (tangent != nullptr) *tangent = t;
  if (bitangent != nullptr) *bitangent = b;
}

Vec3 evaluate_brdf(const Material& material, const Vec3& n, const Vec3& v, const Vec3& l) {
  const float n_dot_l = sculper::geometry::dot(n, l);
  const float n_dot_v = sculper::geometry::dot(n, v);
  if (!(n_dot_l > 0.0f) || !(n_dot_v > 0.0f)) return Vec3{};

  const Vec3 h = sculper::geometry::normalized(v + l);
  const float n_dot_h = sculper::geometry::dot(n, h);
  const float v_dot_h = sculper::geometry::dot(v, h);
  if (!(n_dot_h > 0.0f)) return Vec3{};

  const float alpha = alpha_from_roughness(material.roughness);
  const Vec3 f0 = material_f0(material);
  const Vec3 fresnel = fresnel_schlick(f0, v_dot_h);
  const float distribution = ggx_distribution(n_dot_h, alpha);
  const float visibility = smith_visibility(n_dot_v, n_dot_l, alpha);

  const Vec3 diffuse = material_diffuse(material);
  Vec3 result;
  result.x = diffuse.x / kPi + fresnel.x * distribution * visibility;
  result.y = diffuse.y / kPi + fresnel.y * distribution * visibility;
  result.z = diffuse.z / kPi + fresnel.z * distribution * visibility;
  return result;
}

namespace {

/// Van der Corput radical inverse in base 2: the second dimension of a Hammersley set. Cheap,
/// deterministic and better distributed than `i / N` twice.
float radical_inverse(std::uint32_t bits) {
  bits = (bits << 16u) | (bits >> 16u);
  bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
  bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
  bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
  bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
  return static_cast<float>(bits) * 2.3283064365386963e-10f;
}

}  // namespace

Vec3 ggx_sample_half_vector(const Vec3& n, float alpha, float u1, float u2) {
  const float a = std::max(alpha, kMinAlpha);
  const float a2 = a * a;
  const float clamped_u1 = std::min(std::max(u1, 0.0f), 1.0f);
  const float cos_theta = std::sqrt(std::max(0.0f, (1.0f - clamped_u1) /
                                                      (1.0f + (a2 - 1.0f) * clamped_u1)));
  const float sin_theta = std::sqrt(std::max(0.0f, 1.0f - cos_theta * cos_theta));
  const float phi = 2.0f * kPi * u2;
  Vec3 tangent;
  Vec3 bitangent;
  build_basis(n, &tangent, &bitangent);
  return sculper::geometry::normalized(tangent * (sin_theta * std::cos(phi)) +
                                       bitangent * (sin_theta * std::sin(phi)) + n * cos_theta);
}

float specular_albedo(const Material& material, const Vec3& n, const Vec3& v,
                      std::uint32_t samples) {
  const float n_dot_v = sculper::geometry::dot(n, v);
  if (!(n_dot_v > 0.0f)) return 0.0f;
  const std::uint32_t count = samples < 1 ? 1 : samples;
  const float alpha = alpha_from_roughness(material.roughness);
  const float a2 = alpha * alpha;
  const Vec3 f0 = material_f0(material);

  Vec3 total{};
  for (std::uint32_t index = 0; index < count; ++index) {
    const float u1 = (static_cast<float>(index) + 0.5f) / static_cast<float>(count);
    const float u2 = radical_inverse(index);
    const Vec3 h = ggx_sample_half_vector(n, alpha, u1, u2);
    const float v_dot_h = sculper::geometry::dot(v, h);
    if (!(v_dot_h > 0.0f)) continue;
    const Vec3 l = sculper::geometry::normalized(h * (2.0f * v_dot_h) - v);
    const float n_dot_l = sculper::geometry::dot(n, l);
    if (!(n_dot_l > 0.0f)) continue;
    const float n_dot_h = sculper::geometry::dot(n, h);
    if (!(n_dot_h > 0.0f)) continue;

    const Vec3 fresnel = fresnel_schlick(f0, v_dot_h);
    // Height-correlated Smith, and the sample weight f*cos/pdf, which collapses to
    // F * G2 * (v.h) / (n.v * n.h).
    const float gv = n_dot_l * std::sqrt(n_dot_v * n_dot_v * (1.0f - a2) + a2);
    const float gl = n_dot_v * std::sqrt(n_dot_l * n_dot_l * (1.0f - a2) + a2);
    const float g2 = 2.0f * n_dot_v * n_dot_l / std::max(gv + gl, 1e-12f);
    const float weight = g2 * v_dot_h / std::max(n_dot_v * n_dot_h, 1e-12f);
    total += fresnel * weight;
  }
  const float inverse = 1.0f / static_cast<float>(count);
  return std::max({total.x * inverse, total.y * inverse, total.z * inverse});
}

float white_furnace(const Material& material, const Vec3& n, const Vec3& v,
                    std::uint32_t samples_per_axis) {
  const std::uint32_t samples = samples_per_axis < 1 ? 1 : samples_per_axis;
  Vec3 tangent;
  Vec3 bitangent;
  build_basis(n, &tangent, &bitangent);

  // Uniform over the hemisphere: dω = 2π sinθ dθ dφ, so the estimator is
  // sum(f * cos * 2π) / N with PDF = 1/(2π).
  Vec3 total{};
  const float step = 1.0f / static_cast<float>(samples);
  for (std::uint32_t i = 0; i < samples; ++i) {
    const float cos_theta = (static_cast<float>(i) + 0.5f) * step;  // uniform in cos, not in theta
    const float sin_theta = std::sqrt(std::max(0.0f, 1.0f - cos_theta * cos_theta));
    for (std::uint32_t j = 0; j < samples; ++j) {
      const float phi = 2.0f * kPi * (static_cast<float>(j) + 0.5f) * step;
      const Vec3 direction = tangent * (sin_theta * std::cos(phi)) +
                             bitangent * (sin_theta * std::sin(phi)) + n * cos_theta;
      const Vec3 f = evaluate_brdf(material, n, v, direction);
      total += f * (cos_theta * 2.0f * kPi);
    }
  }
  const float inverse = 1.0f / static_cast<float>(static_cast<std::uint64_t>(samples) * samples);
  return std::max({total.x * inverse, total.y * inverse, total.z * inverse});
}

}  // namespace sculper::shading
