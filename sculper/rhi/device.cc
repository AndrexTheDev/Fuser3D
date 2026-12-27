// SPDX-FileCopyrightText: 2026 the Sculper contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Descriptor arithmetic. The comment that matters is in `texture_bytes`: the number the residency
// manager budgets with has to be the number the allocation really costs, mips included.

#include "../rhi/device.h"

namespace sculper::rhi {

const char* api_name(Api api) {
  switch (api) {
    case Api::Vulkan: return "Vulkan";
    case Api::D3D12: return "D3D12";
    case Api::OpenGL: return "OpenGL";
    case Api::Headless: return "Headless";
  }
  return "?";
}

std::uint32_t bytes_per_pixel(Format format) {
  switch (format) {
    case Format::R8: return 1;
    case Format::RG8: return 2;
    case Format::RGBA8: return 4;
    case Format::RGBA16F: return 8;
    case Format::D32F: return 4;
    case Format::Unknown: break;
  }
  // An unknown format is budgeted as RGBA8. Guessing low would understate a real allocation, and
  // an understated budget is how a "fits" decision turns into a device removal.
  return 4;
}

std::uint16_t pixel_size(Format format) {
  return static_cast<std::uint16_t>(bytes_per_pixel(format));
}

std::uint64_t texture_bytes(const TextureDesc& desc) {
  if (desc.width == 0 || desc.height == 0) {
    return 0;
  }
  const std::uint64_t bpp = bytes_per_pixel(desc.format);
  const std::uint32_t levels = desc.mip_levels == 0 ? 1 : desc.mip_levels;
  std::uint64_t total = 0;
  std::uint32_t width = desc.width;
  std::uint32_t height = desc.height;
  for (std::uint32_t level = 0; level < levels; ++level) {
    total += static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height) * bpp;
    // A mip chain bottoms out at 1x1; asking for more levels must not spin.
    if (width == 1 && height == 1) {
      break;
    }
    width = width > 1 ? width / 2 : 1;
    height = height > 1 ? height / 2 : 1;
  }
  return total;
}

}  // namespace sculper::rhi
