#include "image_file.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>

// Our own copy, static so it can't clash with one in a library or a test.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#define STBI_ONLY_GIF
#define STBI_ONLY_HDR
#include <stb_image.h>

#include <glm/common.hpp>

namespace engine::assets {

namespace {

constexpr int kChannels = 4;

struct PixelsDeleter {
	void operator()(void* pixels) const { stbi_image_free(pixels); }
};

std::optional<DecodedImage> DecodeHdrBytes(const std::span<const uint8_t> bytes) {
	DecodedImage decoded;
	int channels_in_file = 0;
	const std::unique_ptr<float, PixelsDeleter> pixels{stbi_loadf_from_memory(
		bytes.data(),
		static_cast<int>(bytes.size()),
		&decoded.width,
		&decoded.height,
		&channels_in_file,
		3
	)};
	if (pixels == nullptr) return std::nullopt;
	decoded.light.resize(static_cast<size_t>(decoded.width) * static_cast<size_t>(decoded.height));
	const float* channel = pixels.get();
	for (glm::vec3& texel : decoded.light) {
		texel = glm::min(glm::vec3{channel[0], channel[1], channel[2]}, kBrightestLight);
		channel += 3;
	}
	return decoded;
}

} // namespace

std::optional<DecodedImage> DecodeImageFile(const std::string_view path) {
	std::ifstream file{std::filesystem::path{path}, std::ios::binary};
	if (!file) return std::nullopt;
	const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
	return DecodeImageBytes(bytes);
}

std::optional<DecodedImage> DecodeImageBytes(const std::span<const uint8_t> bytes) {
	if (bytes.empty() || bytes.size() > static_cast<size_t>(std::numeric_limits<int>::max())) return std::nullopt;
	if (stbi_is_hdr_from_memory(bytes.data(), static_cast<int>(bytes.size())) != 0) return DecodeHdrBytes(bytes);
	DecodedImage decoded;
	int channels_in_file = 0;
	const std::unique_ptr<stbi_uc, PixelsDeleter> pixels{stbi_load_from_memory(
		bytes.data(),
		static_cast<int>(bytes.size()),
		&decoded.width,
		&decoded.height,
		&channels_in_file,
		kChannels
	)};
	if (pixels == nullptr) return std::nullopt;
	const size_t size = static_cast<size_t>(decoded.width) * static_cast<size_t>(decoded.height) * kChannels;
	decoded.rgba.assign(pixels.get(), pixels.get() + size);
	return decoded;
}

} // namespace engine::assets
