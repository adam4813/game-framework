#include "image_file.hpp"

#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <string_view>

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

// The pixels of a Radiance file that starts with `bytes`: after the header, which an empty line ends, and the size's line.
std::span<const uint8_t> HdrPixels(const std::span<const uint8_t> bytes) {
	const std::string_view text{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
	const size_t header_end = text.find("\n\n");
	if (header_end == std::string_view::npos) return {};
	const size_t size_end = text.find('\n', header_end + 2);
	return size_end == std::string_view::npos ? std::span<const uint8_t>{} : bytes.subspan(size_end + 1);
}

std::optional<DecodedImage> DecodeHdrBytes(const std::span<const uint8_t> bytes) {
	DecodedImage decoded;
	int channels_in_file = 0;
	const auto length = static_cast<int>(bytes.size());
	if (stbi_info_from_memory(bytes.data(), length, &decoded.width, &decoded.height, &channels_in_file) == 0) {
		return std::nullopt;
	}
	const std::span<const uint8_t> rgbe = HdrPixels(bytes);
	// A compressed row starts with 2, 2 and its width's high byte.
	if (rgbe.size() < 4 || decoded.width < 8 || rgbe[0] != 2 || rgbe[1] != 2 || rgbe[2] >= 128) {
		// Uncompressed. Not left to stb_image: GCC 15 at -O2 reads every row but the first wrong there (it jumps into the
		// middle of a loop), and it reads a file that was cut short as black.
		const size_t count = static_cast<size_t>(decoded.width) * static_cast<size_t>(decoded.height);
		if (count == 0 || rgbe.size() / 4 < count) return std::nullopt;
		decoded.light.reserve(count);
		for (size_t i = 0; i < count; ++i) {
			const auto texel = rgbe.subspan(i * 4, 4);
			const float scale = texel[3] == 0 ? 0.0F : std::ldexp(1.0F, texel[3] - (128 + 8));
			decoded.light.push_back(glm::min(glm::vec3{texel[0], texel[1], texel[2]} * scale, kBrightestLight));
		}
		return decoded;
	}
	const std::unique_ptr<float, PixelsDeleter> pixels{
		stbi_loadf_from_memory(bytes.data(), length, &decoded.width, &decoded.height, &channels_in_file, 3)
	};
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
