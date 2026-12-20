// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The material model: what a surface is, in numbers a shader can read and a test can check.
//
// The start of M5's shading half. Everything here runs on the CPU - no GPU, no window, no file -
// which is exactly why it is here first: a BRDF whose normalisation is wrong is wrong in the
// equation, not in the driver, and an equation can be checked in CI on three platforms. The shader
// that will consume these numbers is a translation; the numbers themselves are the contract.
//
// Five decisions, each of them a class of bug:
//
//  * **Metallic-roughness, not the whole Principled tree.** Base colour, metallic, roughness, IOR,
//    specular, emission: that is the set that can be *represented* correctly, and it is glTF 2.0's
//    core for the same reason. Clearcoat, sheen, subsurface and transmission are separate layers
//    with their own compromises; until they exist, a file that asks for them gets a material and a
//    counter (`MaterialReport::unknown_input`), never a silently wrong surface and never a refusal
//    to open the file.
//
//  * **Linear light, sRGB only at the boundary.** `srgb_to_linear` is the exact piecewise transfer
//    function, not `pow(x, 2.2)`: the two differ by up to 3 % in the shadows, and a renderer that
//    lights its shadows 3 % too brightly is a renderer whose artists stop trusting it. Colour
//    pickers hand over sRGB and say so (`PrincipledInputs::base_color_is_srgb`).
//
//  * **Roughness is perceptual, alpha is the slope.** GGX is parameterised by the *slope* alpha, and
//    alpha = roughness^2. Feeding perceptual roughness straight in makes a 0.5 material look like
//    polished chrome and makes the specular lobe diverge as roughness goes to zero - hence the
//    floor `kMinAlpha`. This is the single most common PBR bug in home-grown renderers, so it has a
//    name here (`alpha_from_roughness`) and a test.
//
//  * **F0 comes from the IOR, and specular is a scale of F0.** F0 = ((n-1)/(n+1))^2: 0.04 at n=1.5
//    (glass), 0.02 at n=1.33 (water). Blender's "specular" input is `0.08 * specular` in F0 space,
//    so its default 0.5 lands on 0.04 and therefore on glass - the mapping is written out
//    (`specular_to_ior`) instead of being folklore.
//
//  * **The uniform block is 64 bytes with a fixed layout the tests own.** Four `float4`: base
//    colour and alpha, F0 and metallic, emission and alpha, and a fourth row of bits (texture mask,
//    normal strength, occlusion, flags). `static_assert`s pin the offsets, so a field added in the
//    wrong place fails to compile instead of corrupting a shader three months later.
//
// The BRDF is here for the same reason the geometry is: `evaluate_brdf` is the function the shader
// will mirror, `white_furnace` measures that it does not create energy, and reciprocity
// (`f(v,l) == f(l,v)`) is a property no screenshot can prove.

#pragma once

#include <cstddef>
#include <cstdint>

#include "../geometry/vec3.h"

namespace sculper::shading {

using sculper::geometry::Vec3;

/// The IOR range a material may have. Below 1.0 is not a surface (it is a mirror through a lens);
/// above 3.0 nothing in a scene is plausible and the F0 curve has flattened out anyway.
inline constexpr float kMinIor = 1.0f;
inline constexpr float kMaxIor = 3.0f;

/// The floor of the GGX slope. At alpha = 0 the specular lobe is a delta function; a shader that
/// divides by it produces the white dots every "sparkly" bug report is made of.
inline constexpr float kMinAlpha = 1e-3f;

/// The bytes one material occupies in a uniform buffer. Four float4, no padding to guess about.
inline constexpr std::size_t kMaterialUniformBytes = 64;

/// The surface, in linear light. Every field is a number the GPU reads; none of them is derived
/// lazily in a shader, because "which value is precomputed" is exactly what a shading pass must not
/// leave to chance.
struct Material {
  Vec3 base_color{0.8f, 0.8f, 0.8f};  ///< linear, the diffuse albedo of a dielectric
  float metallic = 0.0f;              ///< 0 = dielectric, 1 = metal; in between is only for blends
  float roughness = 0.5f;             ///< perceptual, 0 = mirror, 1 = chalk
  float ior = 1.5f;                   ///< index of refraction, 1.0 .. 3.0
  float specular = 0.5f;              ///< Blender's F0 scale: 0.5 = 0.04 = glass
  float alpha = 1.0f;                 ///< opacity, 1 = solid
  float normal_strength = 1.0f;       ///< multiplier on a normal map
  float occlusion = 1.0f;             ///< 0 = fully occluded, 1 = open
  Vec3 emission{};                    ///< colour, each channel in [0, 1]
  float emission_strength = 1.0f;     ///< the magnitude, up to 1000: an emitter is not a colour
};

/// The texture slots one material can bind. Five, because that is what the model can use; a sixth
/// slot would have to mean something the shading code does not do yet.
enum class TextureSlot : std::uint8_t { kBaseColor = 0, kMetallicRoughness, kNormal, kEmissive, kOcclusion };

inline constexpr std::uint32_t kTextureSlotCount = 5;

/// Which slots are bound. A bitmask, because that is what the shader branch tests anyway, and
/// because five booleans in a uniform block cost five registers instead of one.
class TextureSet {
 public:
  bool has(TextureSlot slot) const {
    const auto bit = static_cast<std::uint32_t>(slot);
    if (bit >= kTextureSlotCount) return false;
    return (mask_ & (1u << bit)) != 0;
  }

  /// Returns false for a slot that does not exist or is already bound; the caller counts it.
  bool set(TextureSlot slot) {
    const auto bit = static_cast<std::uint32_t>(slot);
    if (bit >= kTextureSlotCount) return false;
    if ((mask_ & (1u << bit)) != 0) return false;
    mask_ |= 1u << bit;
    return true;
  }

  void clear(TextureSlot slot) {
    const auto bit = static_cast<std::uint32_t>(slot);
    if (bit < kTextureSlotCount) mask_ &= ~(1u << bit);
  }

  std::uint32_t mask() const { return mask_; }
  std::uint32_t count() const {
    std::uint32_t total = 0;
    for (std::uint32_t bit = 0; bit < kTextureSlotCount; ++bit) {
      if ((mask_ & (1u << bit)) != 0) ++total;
    }
    return total;
  }
  void reset() { mask_ = 0; }

 private:
  std::uint32_t mask_ = 0;
};

/// What building a material had to fix or could not express. Counted, never silent.
struct MaterialReport {
  std::uint32_t bad_value = 0;      ///< not a number, or outside the range the shader expects
  std::uint32_t unknown_input = 0;  ///< a Principled layer this model has no place for
  std::uint32_t duplicate_slot = 0; ///< a texture slot bound twice
  std::uint32_t refused_slot = 0;   ///< a slot index past the end

  bool clean() const { return bad_value == 0 && unknown_input == 0; }
};

/// Clamps a material into the range the shader can trust and counts what it had to change. A NaN
/// becomes the default value of that field: a broken import must not turn a whole surface black, and
/// must not turn into NaN either - NaN survives every multiplication and shows up as a hole in the
/// frame three passes later.
Material sanitize(const Material& material, MaterialReport* report = nullptr);

/// The subset of Blender's Principled BSDF this model can hold, with the units a Blender importer
/// can actually fill in.
struct PrincipledInputs {
  Vec3 base_color{0.8f, 0.8f, 0.8f};  ///< sRGB unless `base_color_is_srgb` says otherwise
  bool base_color_is_srgb = true;
  float metallic = 0.0f;
  float roughness = 0.5f;
  float ior = 1.5f;
  float specular = 0.5f;
  float alpha = 1.0f;
  Vec3 emission{};
  float emission_strength = 1.0f;
  // Layers this version cannot represent. Non-zero counts once each in `unknown_input`; the rest of
  // the material is still built, because refusing an entire surface over one layer is how a DCC
  // tool loses a scene.
  float transmission = 0.0f;
  float clearcoat = 0.0f;
  float sheen = 0.0f;
  float subsurface = 0.0f;
};

Material from_principled(const PrincipledInputs& inputs, MaterialReport* report = nullptr);

/// Binds the texture at `slot_index` and counts what went wrong: an index past the last slot is
/// `refused_slot`, binding the same slot twice is `duplicate_slot`. Returns whether it bound.
bool bind_texture(TextureSet& textures, std::uint32_t slot_index,
                  MaterialReport* report = nullptr);

// ---------------------------------------------------------------------------------------------
// Colour and the standard conversions
// ---------------------------------------------------------------------------------------------

/// The exact sRGB transfer function (IEC 61966-2-1), in both directions. Not a 2.2 power.
float srgb_to_linear(float srgb);
float linear_to_srgb(float linear);
Vec3 srgb_to_linear(const Vec3& srgb);
Vec3 linear_to_srgb(const Vec3& linear);

/// F0 for a dielectric with index of refraction `ior`: ((n-1)/(n+1))^2, clamped into [0, 1].
float f0_from_ior(float ior);
/// The inverse, for an importer that has an F0 and needs an IOR.
float ior_from_f0(float f0);
/// Blender's specular input is `0.08 * specular` in F0 space, so 0.5 is glass (IOR 1.5).
float specular_to_ior(float specular);

/// The GGX slope for a perceptual roughness: roughness^2, floored at `kMinAlpha`.
float alpha_from_roughness(float roughness);

/// The specular reflectance at normal incidence, per channel: the dielectric F0 (tinted by the
/// specular value) blended towards the base colour by metallic.
Vec3 material_f0(const Material& material);

/// The diffuse albedo: base colour, scaled by "not a metal" and by "what the specular layer already
/// took". The second factor is what keeps a white dielectric from summing to more than one.
Vec3 material_diffuse(const Material& material);

// ---------------------------------------------------------------------------------------------
// The uniform block
// ---------------------------------------------------------------------------------------------

/// Bits in `MaterialUniforms::extras[3]`, so a shader can branch on one integer.
enum MaterialFlag : std::uint32_t {
  kFlagEmissive = 1u << 0,     ///< emission.rgb != 0
  kFlagTextured = 1u << 1,     ///< at least one slot bound
  kFlagTranslucent = 1u << 2,  ///< alpha < 1
};

/// The 64 bytes the shading pass reads. Pinned by `static_assert` in the implementation.
struct MaterialUniforms {
  float base_color[4];  ///< linear rgb, alpha
  float f0[4];          ///< rgb, metallic
  float emission[4];    ///< rgb * strength, GGX slope
  float extras[4];      ///< texture mask (as bits), normal strength, occlusion, flags
};

static_assert(sizeof(MaterialUniforms) == kMaterialUniformBytes, "the uniform block is 64 bytes");

/// Fills the block. The caller has already sanitized the material; this does not clamp, because a
/// silent clamp here would hide the report that `sanitize` exists to produce.
MaterialUniforms pack_material(const Material& material, const TextureSet& textures);

// ---------------------------------------------------------------------------------------------
// The BRDF, on the CPU
// ---------------------------------------------------------------------------------------------

/// Trowbridge-Reitz (GGX) normal distribution: D(h) for the cosine `n_dot_h` and the slope `alpha`.
/// Normalised so that the integral of D(h) * (n.h) over the hemisphere is exactly one - the property
/// the tests check analytically, because it is the one that decides whether a highlight is a
/// highlight or a fireball.
float ggx_distribution(float n_dot_h, float alpha);

/// Smith's masking-shadowing divided by 4*(n.v)*(n.l): the height-correlated form, which is
/// symmetric in v and l - the reason `evaluate_brdf` is reciprocal to the last bit.
float smith_visibility(float n_dot_v, float n_dot_l, float alpha);

/// Schlick's Fresnel approximation, per channel. 1.0 at grazing incidence by construction.
Vec3 fresnel_schlick(const Vec3& f0, float cos_theta);

/// An orthonormal basis around `n`, for integrating over the hemisphere around an arbitrary normal.
void build_basis(const Vec3& n, Vec3* tangent, Vec3* bitangent);

/// The BRDF value (1/sr) for one direction pair, with `n`, `v` and `l` unit vectors. Zero for
/// `n.l <= 0` or `n.v <= 0`: a surface that cannot be seen or cannot be lit reflects nothing.
Vec3 evaluate_brdf(const Material& material, const Vec3& n, const Vec3& v, const Vec3& l);

/// Turns two uniform numbers in [0,1) into a half vector sampled from the GGX distribution around
/// `n`. Every sample lands inside the lobe, which is what makes the albedo below accurate at any
/// roughness - and what a split-sum LUT and an importance-sampled renderer need anyway.
Vec3 ggx_sample_half_vector(const Vec3& n, float alpha, float u1, float u2);

/// The directional albedo of the *specular* lobe alone, importance-sampled with a Hammersley set.
/// This is the number a split-sum LUT stores: accurate at roughness 0.05 (where uniform quadrature
/// sees the lobe once) and at 1.0 (where the lobe is the whole hemisphere).
float specular_albedo(const Material& material, const Vec3& n, const Vec3& v,
                      std::uint32_t samples = 512);

/// The directional albedo in a white furnace: the integral of the BRDF times the cosine over the
/// hemisphere, sampled uniformly with `samples_per_axis^2` directions. A perfect white body returns
/// 1.0; anything above 1.0 is energy out of nothing.
///
/// The quadrature is uniform because the answer is compared against 1.0, not rendered: at a
/// roughness below ~0.3 the specular lobe is narrower than the sample spacing and the estimate is a
/// *lower* bound. The tests therefore assert the upper bound on every material and the lower bound
/// only where the lobe is wide - a smooth metal's albedo needs importance sampling, and that
/// belongs with the GPU path, where a real frame can measure it.
float white_furnace(const Material& material, const Vec3& n, const Vec3& v,
                    std::uint32_t samples_per_axis = 96);

}  // namespace sculper::shading
