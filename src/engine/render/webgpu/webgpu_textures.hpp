#pragma once

#include <array>

#include <webgpu/webgpu_cpp.h>

#include "engine/assets/assets_components.hpp"
#include "engine/gfx/gfx.hpp"

namespace engine::render {

// An image Asset on the GPU: RGBA8 (not sRGB: colors are drawn as stored, as raylib does), with a mip chain built on
// the CPU when its sampler is Mipmapped. No texture for an image whose file failed to load: it draws untextured.
struct GpuTexture {
	wgpu::Texture texture;
	wgpu::TextureView view;
	int width{0};
	int height{0};
	assets::TextureSampler sampler{};
};

// Makes `image`'s texture and uploads its pixels.
[[nodiscard]] GpuTexture UploadImage(const gfx::Gpu& gpu, const assets::ImageData& image);

// Rewrites `texture`'s pixels from `image`, which must have its size and sampler; otherwise uploads it afresh.
void UpdateImage(const gfx::Gpu& gpu, GpuTexture& texture, const assets::ImageData& image);

// One sampler per TextureSampler: Nearest, Linear and Mipmapped (bilinear within the nearest mip level, as raylib
// samples a mipmapped texture), each repeating or clamped.
class TextureSamplers {
public:
	explicit TextureSamplers(const wgpu::Device& device);

	[[nodiscard]] const wgpu::Sampler& For(assets::TextureSampler sampler) const;

private:
	static constexpr size_t kFilterCount = 3; // Nearest, Linear, Mipmapped
	static constexpr size_t kWrapCount = 2;   // Repeat, Clamp
	std::array<wgpu::Sampler, kFilterCount * kWrapCount> samplers_;
};

} // namespace engine::render
