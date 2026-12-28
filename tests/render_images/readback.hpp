#pragma once

#include <expected>
#include <string>

#include <webgpu/webgpu_cpp.h>

#include "engine/gfx/gfx.hpp"
#include "image_compare.hpp"

namespace render_images {

// Copies an RGBA8Unorm texture with CopySrc usage (an offscreen gfx::Surface's) back to the CPU, waiting for the GPU
// to finish everything submitted before it. Fails when the map fails or never completes.
[[nodiscard]] std::expected<Image, std::string> ReadTexture(const engine::gfx::Gpu& gpu, const wgpu::Texture& texture);

} // namespace render_images
