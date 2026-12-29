#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include <glm/vec3.hpp>

#include "assets_components.hpp"

namespace engine::assets {

// An image file decoded on the CPU, row by row from the top, into RGBA8 pixels (width * height * 4 bytes), or for a
// Radiance .hdr into `light` (ImageData::light), with `rgba` empty.
struct DecodedImage {
	int width{0};
	int height{0};
	std::vector<uint8_t> rgba;
	std::vector<glm::vec3> light;
};

// Decodes the image file at `path` (PNG, JPEG, BMP, TGA, a GIF's first frame, or a Radiance .hdr) without a window or
// GPU, so a headless world knows a texture's real size. Empty when the file is missing or can't be decoded.
[[nodiscard]] std::optional<DecodedImage> DecodeImageFile(std::string_view path);

// Decodes an image file held in memory (a glTF's embedded PNG or JPEG), its type told by its bytes. Empty when it can't
// be decoded.
[[nodiscard]] std::optional<DecodedImage> DecodeImageBytes(std::span<const uint8_t> bytes);

// The ImageData of an image read from a file: its pixels, mipmapped and repeating. No pixels (0 x 0) when it couldn't be
// decoded.
[[nodiscard]] inline ImageData FileImageData(std::optional<DecodedImage> decoded) {
	if (!decoded) return {};
	return {
		.width = decoded->width,
		.height = decoded->height,
		.version = 0,
		.rgba = std::move(decoded->rgba),
		.sampler = {.filter = TextureFilter::Mipmapped, .wrap = TextureWrap::Repeat},
		.light = std::move(decoded->light),
	};
}

} // namespace engine::assets
