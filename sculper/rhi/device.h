// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The RHI contract: what the rest of Sculper is allowed to ask a graphics API, and nothing else.
//
// Purpose: docs/03 §2.2 sketches this interface as the boundary between the application and the
// backends (Vulkan, D3D12, GL). The point of the boundary is not abstraction for its own sake -
// it is that everything above it can be built and tested without a GPU, and everything below it
// can be swapped without touching the frame graph.
//
// Design decisions:
//
//  * Handles are small opaque values, not pointers. A pointer that survives an eviction is a
//    dangling pointer; an integer that survives one is a handle the device can refuse. Handle 0
//    is invalid everywhere, so a zero-initialised struct never names a resource.
//
//  * Descriptors describe what a resource *is*; the budget question is asked separately. That
//    keeps `create_*` honest: it either returns a usable handle or it returns nothing, and the
//    reason is available from the device's statistics rather than from a bool parameter nobody
//    reads.
//
//  * No exceptions, no RTTI, no allocation in the interface. The first two because the core is
//    built with them off in the fork, the third because a frame must not pay for the abstraction.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "../core/device_profile.h"
#include "../rhi/pso_cache.h"

namespace sculper::rhi {

enum class Api : std::uint8_t { Vulkan, D3D12, OpenGL, Headless };

const char* api_name(Api api);

/// Capabilities, filled once at device creation (docs/03 §2.2).
struct DeviceCaps {
  Api api = Api::Headless;
  bool bindless = false;
  bool mesh_shader = false;
  bool timeline_semaphores = false;
  bool unified_memory = false;
  bool timestamp_queries = false;
  std::uint64_t vram_budget = 0;
  std::uint64_t vram_budget_min = 0;
  std::uint32_t subgroup_size = 0;
  std::uint32_t max_push_constants = 0;
};

/// Texture formats the core names. Anything unknown is treated as 4 bytes per pixel, which is the
/// pessimistic choice for a budget and the correct one for RGBA8.
enum class Format : std::uint16_t { Unknown = 0, R8 = 1, RG8 = 2, RGBA8 = 3, RGBA16F = 4, D32F = 5 };

std::uint32_t bytes_per_pixel(Format format);
std::uint16_t pixel_size(Format format);  ///< bytes per pixel as a 16-bit field for PipelineKey

struct TextureDesc {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint16_t mip_levels = 1;
  Format format = Format::RGBA8;
  bool render_target = false;
};

struct BufferDesc {
  std::uint64_t bytes = 0;
  std::uint32_t stride = 0;
  bool vertex = false;
};

/// Bytes a texture occupies, mip chain included. The residency manager decides with this number,
/// so it has to be the number the allocation really costs.
std::uint64_t texture_bytes(const TextureDesc& desc);

struct TextureHandle {
  std::uint32_t id = 0;
  constexpr explicit operator bool() const { return id != 0; }
  auto operator<=>(const TextureHandle&) const = default;
};

struct BufferHandle {
  std::uint32_t id = 0;
  constexpr explicit operator bool() const { return id != 0; }
  auto operator<=>(const BufferHandle&) const = default;
};

struct DeviceStats {
  std::uint64_t bytes_resident = 0;
  std::uint64_t bytes_peak = 0;
  std::uint64_t bytes_budget = 0;
  std::uint64_t bytes_hard_limit = 0;
  std::uint32_t textures = 0;
  std::uint32_t buffers = 0;
  std::uint32_t evictions = 0;
  std::uint32_t denials = 0;
  std::uint32_t pipelines_ready = 0;
  std::uint32_t pipelines_pending = 0;
  std::uint32_t pipelines_failed = 0;
  std::uint32_t pso_hits = 0;
  std::uint32_t pso_misses = 0;
};

/// Priority bands for residency. Higher survives longer; 0 is the first to go.
enum class Priority : std::uint8_t { Streaming = 0, Background = 1, Visible = 2, Pinned = 3 };

class Device {
 public:
  virtual ~Device() = default;

  virtual const DeviceCaps& caps() const = 0;

  /// Allocate and make resident, or return an invalid handle. Evicts lower priorities as needed.
  virtual TextureHandle create_texture(const TextureDesc& desc, Priority priority,
                                       std::uint64_t frame) = 0;
  virtual BufferHandle create_buffer(const BufferDesc& desc, Priority priority,
                                     std::uint64_t frame) = 0;

  /// Give the memory back on purpose. Returns false for a handle that is unknown or was evicted.
  virtual bool destroy(TextureHandle handle) = 0;
  virtual bool destroy(BufferHandle handle) = 0;

  /// Mark a handle as used in `frame`, so the LRU order reflects reality.
  virtual bool touch(TextureHandle handle, std::uint64_t frame) = 0;
  virtual bool touch(BufferHandle handle, std::uint64_t frame) = 0;

  /// True when the handle came from this device and was not evicted since.
  virtual bool alive(TextureHandle handle) const = 0;
  virtual bool alive(BufferHandle handle) const = 0;

  virtual DeviceStats stats() const = 0;
};

}  // namespace sculper::rhi
