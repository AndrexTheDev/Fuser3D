// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "cpu_raster.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace sculper::render {
namespace {

using geometry::cross;
using geometry::dot;
using geometry::length;
using geometry::normalized;

constexpr float kPi = 3.14159265358979323846f;

float radians(float degrees) { return degrees * (kPi / 180.0f); }

/// A vertex that carries everything the fill needs: where it is on screen, how deep, and what the
/// lighting needs. Kept as one struct so that clipping interpolates all of it or none of it.
struct Vertex {
  float sx = 0.0f;      ///< screen x in pixels
  float sy = 0.0f;      ///< screen y in pixels, downwards
  float inv_z = 0.0f;   ///< 1/(-view z): interpolated linearly, compared for depth
  Vec3 normal{};        ///< world-space normal, interpolated with perspective weights
};

/// Sutherland-Hodgman against the single plane `view z <= -near`. Attributes are interpolated on the
/// edge that crosses it, which is why the struct above carries the camera-space z as well.
struct ClipVertex {
  Vec3 view{};    ///< camera space: x right, y up, z negative in front
  Vec3 world{};
  Vec3 normal{};
};

ClipVertex interpolate(const ClipVertex& a, const ClipVertex& b, float t) {
  ClipVertex out;
  out.view = geometry::lerp(a.view, b.view, t);
  out.world = geometry::lerp(a.world, b.world, t);
  out.normal = geometry::lerp(a.normal, b.normal, t);
  return out;
}

/// The six-argument view transform, built once per draw: `right`, `up` and `forward` in world space.
struct ViewBasis {
  Vec3 eye{};
  Vec3 right{};
  Vec3 up{};
  Vec3 forward{};
  float focal = 1.0f;  ///< 1 / tan(fov/2)
};

Vec3 to_view(const ViewBasis& basis, const Vec3& point) {
  const Vec3 offset = point - basis.eye;
  return Vec3{dot(offset, basis.right), dot(offset, basis.up), -dot(offset, basis.forward)};
}

float edge_function(float ax, float ay, float bx, float by, float px, float py) {
  return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

std::uint8_t to_byte(float value) {
  if (!(value > 0.0f)) return 0;
  if (value >= 255.0f) return 255;
  return static_cast<std::uint8_t>(value + 0.5f);
}

}  // namespace

namespace {

/// The same basis `draw_mesh` builds, in one place: a pick that computed its own would drift from the
/// picture the moment either changed.
bool make_basis(const Camera& camera, ViewBasis* basis, std::string* error) {
  if (!camera.usable()) {
    if (error != nullptr) *error = camera.problem();
    return false;
  }
  basis->eye = camera.eye;
  basis->forward = normalized(camera.target - camera.eye);
  basis->right = normalized(cross(basis->forward, camera.up));
  basis->up = cross(basis->right, basis->forward);
  basis->focal = 1.0f / std::tan(radians(camera.fov_y_degrees) * 0.5f);
  return true;
}

}  // namespace

bool camera_ray(const Camera& camera, std::int32_t width, std::int32_t height, float x, float y,
                Ray* ray, std::string* error) {
  if (ray == nullptr) {
    if (error != nullptr) *error = "there is nowhere to put the ray";
    return false;
  }
  if (width <= 0 || height <= 0) {
    if (error != nullptr) *error = "the picture has no pixels to aim at";
    return false;
  }
  ViewBasis basis;
  if (!make_basis(camera, &basis, error)) return false;
  const float w = static_cast<float>(width);
  const float h = static_cast<float>(height);
  const float aspect = w / h;
  // The same numbers the fill computes per vertex, inverted: ndc from the pixel, then a direction in
  // view space with z = -1 in front, then the basis that took it there.
  const float ndc_x = (x + 0.5f) / w * 2.0f - 1.0f;
  const float ndc_y = 1.0f - (y + 0.5f) / h * 2.0f;
  const Vec3 direction = basis.forward + basis.right * (ndc_x * aspect / basis.focal) +
                         basis.up * (ndc_y / basis.focal);
  ray->origin = basis.eye;
  ray->direction = normalized(direction);
  return true;
}

bool project_point(const Camera& camera, std::int32_t width, std::int32_t height, const Vec3& point,
                   float* x, float* y) {
  if (x == nullptr || y == nullptr || width <= 0 || height <= 0) return false;
  ViewBasis basis;
  if (!make_basis(camera, &basis, nullptr)) return false;
  const Vec3 view = to_view(basis, point);
  if (!(view.z < -camera.near_plane)) return false;  // behind the camera, or inside the near plane
  const float depth = -view.z;
  const float perspective = 1.0f / depth;
  const float aspect = static_cast<float>(width) / static_cast<float>(height);
  const float ndc_x = view.x * basis.focal * perspective / aspect;
  const float ndc_y = view.y * basis.focal * perspective;
  *x = (ndc_x * 0.5f + 0.5f) * static_cast<float>(width) - 0.5f;
  *y = (0.5f - ndc_y * 0.5f) * static_cast<float>(height) - 0.5f;
  return true;
}

void RasterStats::add(const RasterStats& other) {
  triangles += other.triangles;
  drawn += other.drawn;
  culled += other.culled;
  clipped += other.clipped;
  offscreen += other.offscreen;
  fragments += other.fragments;
  pixels += other.pixels;
  outline += other.outline;
}

Camera Camera::orbit(float yaw_degrees, float pitch_degrees, float distance, const Vec3& target) {
  Camera camera;
  camera.target = target;
  // The pitch is clamped a hair short of the poles: at exactly +-90 degrees the up vector and the
  // view direction are parallel, the basis collapses, and every pixel becomes NaN.
  const float pitch = std::clamp(pitch_degrees, -89.0f, 89.0f);
  const float yaw = radians(yaw_degrees);
  const float elevation = radians(pitch);
  const Vec3 offset{std::cos(elevation) * std::cos(yaw), std::cos(elevation) * std::sin(yaw),
                    std::sin(elevation)};
  camera.eye = target + offset * distance;
  return camera;
}

bool Camera::usable() const {
  if (!geometry::is_finite(eye) || !geometry::is_finite(target) || !geometry::is_finite(up)) {
    return false;
  }
  if (!(fov_y_degrees > 1.0f && fov_y_degrees < 179.0f)) return false;
  if (!(near_plane > 0.0f)) return false;
  const Vec3 forward = normalized(target - eye);
  if (length(forward) < 0.5f) return false;  // eye == target
  const Vec3 right = cross(forward, up);
  return length(right) > 1e-4f * length(forward) * length(up);
}

std::string Camera::problem() const {
  if (!geometry::is_finite(eye) || !geometry::is_finite(target) || !geometry::is_finite(up)) {
    return "camera has a value that is not a number";
  }
  if (!(fov_y_degrees > 1.0f && fov_y_degrees < 179.0f)) {
    return "field of view must be between 1 and 179 degrees, not " +
           std::to_string(fov_y_degrees);
  }
  if (!(near_plane > 0.0f)) return "near plane must be greater than zero";
  if (length(normalized(target - eye)) < 0.5f) return "the camera looks at its own position";
  return "the up vector is parallel to the view direction";
}

bool Renderer::resize(std::int32_t width, std::int32_t height, std::string* reason) {
  if (width <= 0 || height <= 0) {
    if (reason != nullptr) *reason = "a render target needs a positive width and height";
    return false;
  }
  if (static_cast<std::int64_t>(width) * height > 64ll * 1024ll * 1024ll) {
    if (reason != nullptr) *reason = "a render target larger than 64 million pixels is refused";
    return false;
  }
  surface_ = shell::Surface(width, height);
  depth_.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), 0.0f);
  object_ids_.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), -1);
  refusal_ = RasterRefusal::kNone;
  last_error_.clear();
  return surface_.valid();
}

void Renderer::clear(const shell::Rgba& background) {
  surface_.clear(background);
  std::fill(depth_.begin(), depth_.end(), 0.0f);
  std::fill(object_ids_.begin(), object_ids_.end(), -1);
  refusal_ = RasterRefusal::kNone;
  last_error_.clear();
}

bool Renderer::draw_mesh(const Camera& camera, const Light& light, const shell::Rgba& base,
                         const ObjMesh& mesh, std::int32_t object_id, RasterStats* stats) {
  RasterStats local;
  if (stats != nullptr) *stats = local;
  refusal_ = RasterRefusal::kNone;
  last_error_.clear();

  if (!surface_.valid()) {
    refusal_ = RasterRefusal::kNoTarget;
    last_error_ = "no render target: resize() has not succeeded";
    return false;
  }
  if (!camera.usable()) {
    refusal_ = RasterRefusal::kBadCamera;
    last_error_ = camera.problem();
    return false;
  }
  if (mesh.positions.empty() || mesh.indices.size() < 3) {
    refusal_ = RasterRefusal::kEmptyMesh;
    last_error_ = "the mesh has no triangles";
    return false;
  }
  const std::size_t vertex_count = mesh.positions.size();
  for (std::uint32_t index : mesh.indices) {
    if (index >= vertex_count) {
      refusal_ = RasterRefusal::kBadIndex;
      last_error_ = "the mesh names vertex " + std::to_string(index) + " of " +
                    std::to_string(vertex_count);
      return false;
    }
  }

  ViewBasis basis;
  if (!make_basis(camera, &basis, nullptr)) {
    refusal_ = RasterRefusal::kBadCamera;
    last_error_ = camera.problem();
    return false;
  }

  const float width = static_cast<float>(surface_.width());
  const float height = static_cast<float>(surface_.height());
  const float aspect = width / height;
  const float near_plane = camera.near_plane;
  const bool has_normals = mesh.normals.size() == mesh.positions.size();
  const Vec3 to_light = normalized(-light.direction);
  const float ambient = std::clamp(light.ambient, 0.0f, 1.0f);

  std::uint8_t* pixels = surface_.data();
  const std::int32_t pixel_width = surface_.width();
  const std::int32_t pixel_height = surface_.height();

  local.triangles = static_cast<std::uint32_t>(mesh.indices.size() / 3);

  for (std::size_t triangle = 0; triangle + 2 < mesh.indices.size(); triangle += 3) {
    const std::uint32_t i0 = mesh.indices[triangle + 0];
    const std::uint32_t i1 = mesh.indices[triangle + 1];
    const std::uint32_t i2 = mesh.indices[triangle + 2];

    ClipVertex corners[3];
    const std::uint32_t indices[3] = {i0, i1, i2};
    for (int index = 0; index < 3; ++index) {
      const Vec3& position = mesh.positions[indices[index]];
      corners[index].world = position;
      corners[index].view = to_view(basis, position);
      corners[index].normal = has_normals ? mesh.normals[indices[index]] : Vec3{};
    }

    // Flat shading needs one normal for the triangle. Newell's, for the same reason the mesh code
    // uses it: a degenerate triangle has no cross product direction, and a fallback is better than
    // a NaN that spreads into every pixel of the next frame.
    Vec3 face_normal = normalized(cross(corners[1].world - corners[0].world,
                                        corners[2].world - corners[0].world));
    if (!has_normals) {
      for (ClipVertex& corner : corners) corner.normal = face_normal;
    }

    // Near-plane clip. Vertices in front have `view.z <= -near`; everything else is cut away and the
    // crossing gets an interpolated vertex - which is why the interpolation is over the whole
    // ClipVertex and not just the position.
    ClipVertex polygon[4];
    std::uint32_t polygon_count = 0;
    for (int index = 0; index < 3; ++index) {
      const ClipVertex& current = corners[index];
      const ClipVertex& next = corners[(index + 1) % 3];
      const bool current_in = current.view.z <= -near_plane;
      const bool next_in = next.view.z <= -near_plane;
      if (current_in) polygon[polygon_count++] = current;
      if (current_in != next_in) {
        const float denominator = next.view.z - current.view.z;
        if (denominator != 0.0f) {
          const float t = (-near_plane - current.view.z) / denominator;
          polygon[polygon_count++] = interpolate(current, next, t);
        }
      }
    }
    if (polygon_count < 3) {
      ++local.culled;
      continue;
    }
    if (polygon_count != 3) ++local.clipped;

    for (std::uint32_t fan = 1; fan + 1 < polygon_count; ++fan) {
      Vertex vertices[3];
      const ClipVertex* source[3] = {&polygon[0], &polygon[fan], &polygon[fan + 1]};
      bool any_offscreen = true;
      for (int index = 0; index < 3; ++index) {
        const ClipVertex& corner = *source[index];
        const float depth = -corner.view.z;  // positive in front
        const float perspective = 1.0f / depth;
        const float ndc_x = corner.view.x * basis.focal * perspective / aspect;
        const float ndc_y = corner.view.y * basis.focal * perspective;
        vertices[index].sx = (ndc_x * 0.5f + 0.5f) * width;
        vertices[index].sy = (0.5f - ndc_y * 0.5f) * height;
        vertices[index].inv_z = perspective;
        vertices[index].normal = corner.normal;
        if (vertices[index].sx >= -width && vertices[index].sx <= 2.0f * width &&
            vertices[index].sy >= -height && vertices[index].sy <= 2.0f * height) {
          any_offscreen = false;
        }
      }
      if (any_offscreen) {
        ++local.offscreen;
        continue;
      }

      // Winding, in screen space with y pointing down. A counter-clockwise triangle in the world (the
      // OBJ convention, seen from outside) arrives *clockwise* here because the screen's y axis points
      // down, and a clockwise triangle has a negative area with this edge function.
      float area = edge_function(vertices[0].sx, vertices[0].sy, vertices[1].sx, vertices[1].sy,
                                 vertices[2].sx, vertices[2].sy);
      if (area >= 0.0f) {
        ++local.culled;
        continue;
      }
      ++local.drawn;

      // Flip to the positive orientation, so that "inside" is `w >= 0` on every edge below.
      std::swap(vertices[1], vertices[2]);
      area = -area;
      const float inverse_area = 1.0f / area;

      float min_x = std::min({vertices[0].sx, vertices[1].sx, vertices[2].sx});
      float max_x = std::max({vertices[0].sx, vertices[1].sx, vertices[2].sx});
      float min_y = std::min({vertices[0].sy, vertices[1].sy, vertices[2].sy});
      float max_y = std::max({vertices[0].sy, vertices[1].sy, vertices[2].sy});

      const std::int32_t x0 = std::max(0, static_cast<std::int32_t>(std::floor(min_x)));
      const std::int32_t x1 = std::min(pixel_width - 1, static_cast<std::int32_t>(std::ceil(max_x)));
      const std::int32_t y0 = std::max(0, static_cast<std::int32_t>(std::floor(min_y)));
      const std::int32_t y1 = std::min(pixel_height - 1, static_cast<std::int32_t>(std::ceil(max_y)));
      if (x0 > x1 || y0 > y1) {
        ++local.offscreen;  // inside the loose bounds above, outside the surface
        continue;
      }

      for (std::int32_t y = y0; y <= y1; ++y) {
        const float py = static_cast<float>(y) + 0.5f;
        for (std::int32_t x = x0; x <= x1; ++x) {
          const float px = static_cast<float>(x) + 0.5f;
          const float w0 = edge_function(vertices[1].sx, vertices[1].sy, vertices[2].sx,
                                         vertices[2].sy, px, py);
          const float w1 = edge_function(vertices[2].sx, vertices[2].sy, vertices[0].sx,
                                         vertices[0].sy, px, py);
          const float w2 = edge_function(vertices[0].sx, vertices[0].sy, vertices[1].sx,
                                         vertices[1].sy, px, py);
          // `>=` on every edge: no cracks along a shared edge, and where both triangles claim a
          // pixel the strict depth test below means the second one writes nothing.
          if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;
          ++local.fragments;

          const float b0 = w0 * inverse_area;
          const float b1 = w1 * inverse_area;
          const float b2 = w2 * inverse_area;

          // Perspective-correct depth: `1/z` is linear in screen space, `z` is not.
          const float inv_z = b0 * vertices[0].inv_z + b1 * vertices[1].inv_z +
                              b2 * vertices[2].inv_z;
          const std::size_t at = static_cast<std::size_t>(y) * static_cast<std::size_t>(pixel_width) +
                                 static_cast<std::size_t>(x);
          if (!(inv_z > depth_[at])) continue;  // behind what is already there
          depth_[at] = inv_z;
          object_ids_[at] = object_id;  // the depth test already decided who owns this pixel
          ++local.pixels;

          float intensity = ambient;
          if (inv_z > 0.0f) {
            const float weight = inv_z;
            const Vec3 normal = normalized(
                (vertices[0].normal * (b0 * vertices[0].inv_z) +
                 vertices[1].normal * (b1 * vertices[1].inv_z) +
                 vertices[2].normal * (b2 * vertices[2].inv_z)) /
                weight);
            const float lambert = std::max(0.0f, dot(normal, to_light));
            intensity = ambient + (1.0f - ambient) * lambert;
          }

          const std::size_t pixel = at * 4;
          pixels[pixel + 0] = to_byte(static_cast<float>(base.r) * intensity);
          pixels[pixel + 1] = to_byte(static_cast<float>(base.g) * intensity);
          pixels[pixel + 2] = to_byte(static_cast<float>(base.b) * intensity);
          pixels[pixel + 3] = 255;
        }
      }
    }
  }

  if (stats != nullptr) *stats = local;
  return true;
}

shell::Surface downsample(const shell::Surface& source, std::int32_t width, std::int32_t height) {
  if (!source.valid() || width <= 0 || height <= 0) return shell::Surface();
  shell::Surface out(width, height);
  const std::int32_t sx = source.width();
  const std::int32_t sy = source.height();
  const std::uint8_t* input = source.data();
  std::uint8_t* target = out.data();

  // Box filter over the whole source rectangle that maps to each output pixel, with integer bounds so
  // that no pixel is counted twice and none is left out.
  for (std::int32_t y = 0; y < height; ++y) {
    const std::int32_t y0 = y * sy / height;
    const std::int32_t y1 = std::max(y0 + 1, (y + 1) * sy / height);
    for (std::int32_t x = 0; x < width; ++x) {
      const std::int32_t x0 = x * sx / width;
      const std::int32_t x1 = std::max(x0 + 1, (x + 1) * sx / width);
      std::uint32_t sum[4] = {0, 0, 0, 0};
      std::uint32_t count = 0;
      for (std::int32_t source_y = y0; source_y < y1 && source_y < sy; ++source_y) {
        for (std::int32_t source_x = x0; source_x < x1 && source_x < sx; ++source_x) {
          const std::size_t at = (static_cast<std::size_t>(source_y) * static_cast<std::size_t>(sx) +
                                  static_cast<std::size_t>(source_x)) *
                                 4;
          for (std::size_t channel = 0; channel < 4; ++channel) sum[channel] += input[at + channel];
          ++count;
        }
      }
      const std::size_t at = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                              static_cast<std::size_t>(x)) *
                             4;
      const std::uint32_t safe = count == 0 ? 1u : count;
      for (std::size_t channel = 0; channel < 4; ++channel) {
        target[at + channel] = static_cast<std::uint8_t>((sum[channel] + safe / 2) / safe);
      }
    }
  }
  return out;
}

std::uint32_t outline_ids(const std::int32_t* ids, std::int32_t width, std::int32_t height,
                          const std::int32_t* selected, std::size_t count, shell::Surface* surface,
                          const shell::Rgba& colour) {
  if (ids == nullptr || surface == nullptr || selected == nullptr || count == 0) return 0;
  if (!surface->valid() || surface->width() != width || surface->height() != height) return 0;
  const auto is_selected = [selected, count](std::int32_t id) {
    if (id < 0) return false;
    for (std::size_t index = 0; index < count; ++index) {
      if (selected[index] == id) return true;
    }
    return false;
  };
  std::uint8_t* pixels = surface->data();
  std::uint32_t painted = 0;
  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < width; ++x) {
      const std::size_t at = static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                             static_cast<std::size_t>(x);
      if (is_selected(ids[at])) continue;
      const bool left = x > 0 && is_selected(ids[at - 1]);
      const bool right = x + 1 < width && is_selected(ids[at + 1]);
      const bool up = y > 0 && is_selected(ids[at - static_cast<std::size_t>(width)]);
      const bool down =
          y + 1 < height && is_selected(ids[at + static_cast<std::size_t>(width)]);
      if (!left && !right && !up && !down) continue;
      // Straight store, like the fill: the outline is opaque and premultiplied by construction.
      pixels[at * 4 + 0] = colour.r;
      pixels[at * 4 + 1] = colour.g;
      pixels[at * 4 + 2] = colour.b;
      pixels[at * 4 + 3] = colour.a;
      ++painted;
    }
  }
  return painted;
}

std::uint32_t Renderer::outline(const std::int32_t* selected, std::size_t count,
                                const shell::Rgba& colour) {
  return outline_ids(object_ids_.data(), surface_.width(), surface_.height(), selected, count,
                     &surface_, colour);
}

bool downsample_ids(const std::int32_t* source, std::int32_t source_width,
                    std::int32_t source_height, std::int32_t width, std::int32_t height,
                    std::vector<std::int32_t>* out, std::string* error) {
  if (out == nullptr) {
    if (error != nullptr) *error = "there is nowhere to put the id buffer";
    return false;
  }
  if (source == nullptr) {
    if (error != nullptr) *error = "there is no id buffer to downsample";
    return false;
  }
  if (source_width <= 0 || source_height <= 0 || width <= 0 || height <= 0) {
    if (error != nullptr) *error = "an id buffer needs positive sizes";
    return false;
  }
  out->assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), -1);
  std::vector<std::pair<std::int32_t, std::int32_t>> counts;  // (id, how many source pixels)
  for (std::int32_t y = 0; y < height; ++y) {
    const std::int32_t y0 = static_cast<std::int32_t>(
        static_cast<std::int64_t>(y) * source_height / height);
    const std::int32_t y1 = std::max<std::int32_t>(
        y0 + 1, static_cast<std::int32_t>(static_cast<std::int64_t>(y + 1) * source_height / height));
    for (std::int32_t x = 0; x < width; ++x) {
      const std::int32_t x0 = static_cast<std::int32_t>(
          static_cast<std::int64_t>(x) * source_width / width);
      const std::int32_t x1 = std::max<std::int32_t>(
          x0 + 1,
          static_cast<std::int32_t>(static_cast<std::int64_t>(x + 1) * source_width / width));
      counts.clear();
      for (std::int32_t sy = y0; sy < y1 && sy < source_height; ++sy) {
        for (std::int32_t sx = x0; sx < x1 && sx < source_width; ++sx) {
          const std::int32_t id =
              source[static_cast<std::size_t>(sy) * static_cast<std::size_t>(source_width) +
                     static_cast<std::size_t>(sx)];
          bool seen = false;
          for (auto& entry : counts) {
            if (entry.first == id) {
              ++entry.second;
              seen = true;
              break;
            }
          }
          if (!seen) counts.emplace_back(id, 1);
        }
      }
      // Majority, and on a tie the smaller id - the background is -1 and therefore loses only a
      // genuine majority. A silhouette that follows a coin flip would move between two runs.
      std::int32_t best_id = -1;
      std::int32_t best_count = 0;
      for (const auto& entry : counts) {
        if (entry.second > best_count || (entry.second == best_count && entry.first < best_id)) {
          best_id = entry.first;
          best_count = entry.second;
        }
      }
      (*out)[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
             static_cast<std::size_t>(x)] = best_id;
    }
  }
  return true;
}

}  // namespace sculper::render
