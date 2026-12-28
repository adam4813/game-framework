#include <cstring>
#include <string>

#include <raylib.h>

#include "engine/assets/image_file.hpp"

namespace engine::assets {

namespace {

// Copies a decoded raylib image into RGBA8 pixels and frees it; empty when raylib couldn't decode it.
std::optional<DecodedImage> TakeImage(::Image image) {
	if (image.data == nullptr || image.width <= 0 || image.height <= 0) {
		::UnloadImage(image);
		return std::nullopt;
	}
	::ImageFormat(&image, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);

	DecodedImage decoded{.width = image.width, .height = image.height};
	decoded.rgba.resize(static_cast<size_t>(image.width) * static_cast<size_t>(image.height) * 4U);
	std::memcpy(decoded.rgba.data(), image.data, decoded.rgba.size());
	::UnloadImage(image);
	return decoded;
}

} // namespace

// raylib's LoadImage decodes on the CPU only (stb_image and friends), so it works in a headless world too.
std::optional<DecodedImage> DecodeImageFile(const std::string_view path) {
	const std::string file{path};
	if (file.empty() || !::FileExists(file.c_str())) {
		return std::nullopt;
	}
	return TakeImage(::LoadImage(file.c_str()));
}

std::optional<DecodedImage> DecodeImageBytes(const std::span<const uint8_t> bytes, const std::string_view extension) {
	if (bytes.empty()) {
		return std::nullopt;
	}
	const std::string type{extension};
	return TakeImage(::LoadImageFromMemory(type.c_str(), bytes.data(), static_cast<int>(bytes.size())));
}

} // namespace engine::assets
