#pragma once

#include <array>

#include <webgpu/webgpu_cpp.h>

#include "engine/assets/assets_components.hpp"
#include "engine/gfx/gfx.hpp"

namespace engine::render {

// What a shader gets from an image's texels: Stored, the bytes as they are (the 2D list, which blends sRGB-encoded
// values, normal and ORM maps, and a surface shader's own textures, which may hold data), or Color, their sRGB decoded to linear before
// filtering (a material's color maps).
enum class TexelRead : uint8_t { Stored, Color };

// An image Asset on the GPU: an RGBA8 texture per TexelRead something draws it with, made on first use. They can't share
// one: a mip chain (built on the CPU when the sampler is Mipmapped) averages encoded values for one, linear for the
// other. No texture for an image whose file failed to load, or an .hdr's: it draws untextured.
struct GpuTexture {
	std::array<wgpu::Texture, 2> textures; // by TexelRead
	std::array<wgpu::TextureView, 2> views;
	int width{0};
	int height{0};
	assets::TextureSampler sampler{};
	bool has_pixels{false}; // whether the image has the RGBA8 pixels its size says
	bool warned{false};     // an .hdr's, once something drew with it

	[[nodiscard]] const wgpu::TextureView& View(const TexelRead read) const { return views[static_cast<size_t>(read)]; }
};

// `image`'s entry, with no texture yet.
[[nodiscard]] GpuTexture DescribeImage(const assets::ImageData& image);

// Makes and uploads `texture`'s copy for `read` from `image`, which it describes and which has its pixels.
void UploadImage(const gfx::Gpu& gpu, GpuTexture& texture, const assets::ImageData& image, TexelRead read);

// Rewrites the pixels of the copies `texture` has from `image`. An image of another size or sampler drops them instead.
void UpdateImage(const gfx::Gpu& gpu, GpuTexture& texture, const assets::ImageData& image);

// One sampler per TextureSampler: Nearest, Linear and Mipmapped (bilinear within the nearest mip level),
// each repeating or clamped.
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
