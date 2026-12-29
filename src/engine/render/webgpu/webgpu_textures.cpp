#include "webgpu_textures.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <vector>

#include "engine/core/srgb.hpp"

namespace engine::render {

namespace {

uint32_t MipCount(const assets::ImageData& image) {
	if (image.sampler.filter != assets::TextureFilter::Mipmapped) return 1;
	return std::bit_width(static_cast<uint32_t>(std::max(image.width, image.height)));
}

// sRGB both ways by table, for the million texels of a big image: every byte's linear value, and the byte of each of
// kLinearSteps + 1 linear values, close enough together that a byte comes back from its own linear value.
constexpr int kLinearSteps = 4095;
struct SrgbTables {
	std::array<float, 256> linear{};
	std::array<uint8_t, kLinearSteps + 1> encoded{};

	SrgbTables() {
		for (size_t i = 0; i < linear.size(); ++i) {
			linear[i] = core::SrgbToLinear(static_cast<float>(i) / core::kRgbaChannelMax);
		}
		for (size_t i = 0; i < encoded.size(); ++i) {
			const float value = core::LinearToSrgb(static_cast<float>(i) / static_cast<float>(kLinearSteps));
			encoded[i] = static_cast<uint8_t>(value * core::kRgbaChannelMax + 0.5F);
		}
	}
};

// The next mip level of an RGBA8 level: each texel the average of up to 2 x 2 below it (an odd edge keeps its last
// row or column), as glGenerateMipmap's box filter does. For Color the rgb averages are of linear light.
std::vector<uint8_t>
HalveLevel(const std::vector<uint8_t>& rgba, const int width, const int height, const TexelRead read) {
	static const SrgbTables kSrgb;
	const int half_w = std::max(width / 2, 1);
	const int half_h = std::max(height / 2, 1);
	std::vector<uint8_t> out(static_cast<size_t>(half_w * half_h * 4));
	for (int y = 0; y < half_h; ++y) {
		for (int x = 0; x < half_w; ++x) {
			for (int c = 0; c < 4; ++c) {
				const bool decode = read == TexelRead::Color && c < 3;
				int sum = 0;
				float light = 0.0F;
				int count = 0;
				for (int dy = 0; dy < 2; ++dy) {
					for (int dx = 0; dx < 2; ++dx) {
						const int sx = std::min(x * 2 + dx, width - 1);
						const int sy = std::min(y * 2 + dy, height - 1);
						const uint8_t texel = rgba[static_cast<size_t>((sy * width + sx) * 4 + c)];
						sum += texel;
						if (decode) light += kSrgb.linear[texel];
						++count;
					}
				}
				const float step = light / static_cast<float>(count) * static_cast<float>(kLinearSteps) + 0.5F;
				out[static_cast<size_t>((y * half_w + x) * 4 + c)] =
					decode ? kSrgb.encoded[static_cast<size_t>(step)]
						   : static_cast<uint8_t>((sum + count / 2) / count);
			}
		}
	}
	return out;
}

void WriteLevels(
	const gfx::Gpu& gpu,
	const wgpu::Texture& texture,
	const assets::ImageData& image,
	const TexelRead read
) {
	std::vector<uint8_t> level = image.rgba;
	int width = image.width;
	int height = image.height;
	const uint32_t mips = texture.GetMipLevelCount();
	for (uint32_t mip = 0; mip < mips; ++mip) {
		if (mip > 0) {
			level = HalveLevel(level, width, height, read);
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

GpuTexture DescribeImage(const assets::ImageData& image) {
	const auto bytes = static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4;
	return {
		.width = image.width,
		.height = image.height,
		.sampler = image.sampler,
		.has_pixels = image.width > 0 && image.height > 0 && image.rgba.size() >= bytes,
	};
}

void UploadImage(
	const gfx::Gpu& gpu,
	GpuTexture& texture,
	const assets::ImageData& image,
	const TexelRead read
) {
	const wgpu::TextureDescriptor descriptor{
		.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst,
		.size = {.width = static_cast<uint32_t>(image.width), .height = static_cast<uint32_t>(image.height)},
		.format = read == TexelRead::Color ? wgpu::TextureFormat::RGBA8UnormSrgb : wgpu::TextureFormat::RGBA8Unorm,
		.mipLevelCount = MipCount(image),
	};
	const auto slot = static_cast<size_t>(read);
	texture.textures[slot] = gpu.device.CreateTexture(&descriptor);
	texture.views[slot] = texture.textures[slot].CreateView();
	WriteLevels(gpu, texture.textures[slot], image, read);
}

void UpdateImage(const gfx::Gpu& gpu, GpuTexture& texture, const assets::ImageData& image) {
	GpuTexture described = DescribeImage(image);
	const bool same_shape = texture.width == described.width && texture.height == described.height
							&& texture.sampler == described.sampler;
	if (!same_shape || !described.has_pixels) {
		texture = std::move(described);
		return;
	}
	texture.has_pixels = true;
	for (const TexelRead read : {TexelRead::Stored, TexelRead::Color}) {
		const wgpu::Texture& copy = texture.textures[static_cast<size_t>(read)];
		if (copy) WriteLevels(gpu, copy, image, read);
	}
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
