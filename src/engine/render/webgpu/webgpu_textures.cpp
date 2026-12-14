#include "webgpu_textures.hpp"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <vector>

namespace engine::render {

namespace {

uint32_t MipCount(const assets::ImageData& image) {
	if (image.sampler.filter != assets::TextureFilter::Mipmapped) return 1;
	return std::bit_width(static_cast<uint32_t>(std::max(image.width, image.height)));
}

// The next mip level of an RGBA8 level: each texel the average of up to 2 x 2 below it (an odd edge keeps its last
// row or column), as glGenerateMipmap's box filter does.
std::vector<uint8_t> HalveLevel(const std::vector<uint8_t>& rgba, const int width, const int height) {
	const int half_w = std::max(width / 2, 1);
	const int half_h = std::max(height / 2, 1);
	std::vector<uint8_t> out(static_cast<size_t>(half_w * half_h * 4));
	for (int y = 0; y < half_h; ++y) {
		for (int x = 0; x < half_w; ++x) {
			for (int c = 0; c < 4; ++c) {
				int sum = 0;
				int count = 0;
				for (int dy = 0; dy < 2; ++dy) {
					for (int dx = 0; dx < 2; ++dx) {
						const int sx = std::min(x * 2 + dx, width - 1);
						const int sy = std::min(y * 2 + dy, height - 1);
						sum += rgba[static_cast<size_t>((sy * width + sx) * 4 + c)];
						++count;
					}
				}
				out[static_cast<size_t>((y * half_w + x) * 4 + c)] = static_cast<uint8_t>((sum + count / 2) / count);
			}
		}
	}
	return out;
}

void WriteLevels(const gfx::Gpu& gpu, const wgpu::Texture& texture, const assets::ImageData& image) {
	std::vector<uint8_t> level = image.rgba;
	int width = image.width;
	int height = image.height;
	const uint32_t mips = texture.GetMipLevelCount();
	for (uint32_t mip = 0; mip < mips; ++mip) {
		if (mip > 0) {
			level = HalveLevel(level, width, height);
			width = std::max(width / 2, 1);
			height = std::max(height / 2, 1);
		}
		const wgpu::TexelCopyTextureInfo destination{.texture = texture, .mipLevel = mip};
		const wgpu::TexelCopyBufferLayout layout{
			.bytesPerRow = static_cast<uint32_t>(width * 4),
			.rowsPerImage = static_cast<uint32_t>(height),
		};
		const wgpu::Extent3D size{.width = static_cast<uint32_t>(width), .height = static_cast<uint32_t>(height)};
		gpu.queue.WriteTexture(&destination, level.data(), level.size(), &layout, &size);
	}
}

size_t SamplerIndex(const assets::TextureSampler sampler) {
	return static_cast<size_t>(sampler.filter) * 2 + (sampler.wrap == assets::TextureWrap::Clamp ? 1U : 0U);
}

} // namespace

GpuTexture UploadImage(const gfx::Gpu& gpu, const assets::ImageData& image) {
	GpuTexture out{.width = image.width, .height = image.height, .sampler = image.sampler};
	const auto bytes = static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4;
	if (image.width <= 0 || image.height <= 0 || image.rgba.size() < bytes) return out;
	const wgpu::TextureDescriptor descriptor{
		.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst,
		.size = {.width = static_cast<uint32_t>(image.width), .height = static_cast<uint32_t>(image.height)},
		.format = wgpu::TextureFormat::RGBA8Unorm,
		.mipLevelCount = MipCount(image),
	};
	out.texture = gpu.device.CreateTexture(&descriptor);
	out.view = out.texture.CreateView();
	WriteLevels(gpu, out.texture, image);
	return out;
}

void UpdateImage(const gfx::Gpu& gpu, GpuTexture& texture, const assets::ImageData& image) {
	const auto bytes = static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4;
	const bool same_shape =
		texture.width == image.width && texture.height == image.height && texture.sampler == image.sampler;
	if (texture.texture && same_shape && image.rgba.size() >= bytes) {
		WriteLevels(gpu, texture.texture, image);
		return;
	}
	texture = UploadImage(gpu, image);
}

TextureSamplers::TextureSamplers(const wgpu::Device& device) {
	for (const auto filter :
		 {assets::TextureFilter::Nearest, assets::TextureFilter::Linear, assets::TextureFilter::Mipmapped}) {
		for (const auto wrap : {assets::TextureWrap::Repeat, assets::TextureWrap::Clamp}) {
			const auto address =
				wrap == assets::TextureWrap::Clamp ? wgpu::AddressMode::ClampToEdge : wgpu::AddressMode::Repeat;
			const auto texel =
				filter == assets::TextureFilter::Nearest ? wgpu::FilterMode::Nearest : wgpu::FilterMode::Linear;
			wgpu::SamplerDescriptor descriptor;
			descriptor.addressModeU = address;
			descriptor.addressModeV = address;
			descriptor.magFilter = texel;
			descriptor.minFilter = texel;
			descriptor.mipmapFilter = wgpu::MipmapFilterMode::Nearest;
			samplers_[SamplerIndex({.filter = filter, .wrap = wrap})] = device.CreateSampler(&descriptor);
		}
	}
}

const wgpu::Sampler& TextureSamplers::For(const assets::TextureSampler sampler) const {
	return samplers_[SamplerIndex(sampler)];
}

} // namespace engine::render
