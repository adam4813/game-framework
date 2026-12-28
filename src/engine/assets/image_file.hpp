#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "assets_components.hpp"

namespace engine::assets {

// An image file decoded on the CPU into RGBA8 pixels, row by row from the top: width * height * 4 bytes.
struct DecodedImage {
	int width{0};
	int height{0};
	std::vector<uint8_t> rgba;
};

// Decodes the image file at `path` (PNG, BMP, GIF, QOI, ...) into RGBA8 pixels without a window or GPU, so a
// headless world knows a texture's real size. Empty when the file is missing or can't be decoded.
[[nodiscard]] std::optional<DecodedImage> DecodeImageFile(std::string_view path);

// Decodes an image file held in memory (a glTF's embedded PNG or JPEG), whose type is named by `extension` (".png",
// ".jpg"). Empty when it can't be decoded.
[[nodiscard]] std::optional<DecodedImage> DecodeImageBytes(std::span<const uint8_t> bytes, std::string_view extension);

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
	};
}

} // namespace engine::assets
