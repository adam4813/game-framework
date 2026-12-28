#include "image_compare.hpp"

#include <algorithm>
#include <cstdlib>

// Our own copies, static so they can't clash with another library's (the engine decodes images with stb too).
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STB_ONLY_PNG
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image.h>
#include <stb_image_write.h>

namespace render_images {

namespace {

constexpr int kChannels = 4;
constexpr uint8_t kFaint = 4; // the golden's brightness is divided by this in a diff's matching pixels
constexpr uint8_t kFull = 255;
constexpr uint8_t kGrayBase = 32; // so a black golden pixel still reads as "matched" in a diff

} // namespace

Comparison Compare(const Image& actual, const Image& golden, const Tolerance& tolerance) {
	Comparison result;
	result.same_size = actual.width == golden.width
					   && actual.height == golden.height
					   && actual.rgba.size() == golden.rgba.size()
					   && actual.rgba.size() == static_cast<size_t>(actual.width) * actual.height * kChannels;
	if (!result.same_size) {
		return result;
	}
	result.pixels = static_cast<int64_t>(actual.width) * actual.height;
	result.diff = {.width = actual.width, .height = actual.height, .rgba = std::vector<uint8_t>(actual.rgba.size())};
	for (size_t i = 0; i < actual.rgba.size(); i += kChannels) {
		int worst = 0;
		for (size_t c = 0; c < kChannels; ++c) {
			worst = std::max(worst, std::abs(int{actual.rgba[i + c]} - int{golden.rgba[i + c]}));
		}
		result.max_channel = std::max(result.max_channel, worst);
		uint8_t* out = &result.diff.rgba[i];
		out[3] = kFull;
		if (worst > tolerance.channel) {
			++result.over;
			out[0] = kFull;
		}
		else if (worst > 0) {
			out[0] = kFull;
			out[1] = kFull;
		}
		else {
			const auto gray = static_cast<uint8_t>(
				kGrayBase + (golden.rgba[i] + golden.rgba[i + 1] + golden.rgba[i + 2]) / (3 * kFaint)
			);
			out[0] = out[1] = out[2] = gray;
		}
	}
	return result;
}

double LitShare(const Image& image, const int threshold) {
	if (image.rgba.empty()) {
		return 0.0;
	}
	int64_t lit = 0;
	for (size_t i = 0; i + 2 < image.rgba.size(); i += kChannels) {
		if (image.rgba[i] > threshold || image.rgba[i + 1] > threshold || image.rgba[i + 2] > threshold) {
			++lit;
		}
	}
	const size_t pixels = image.rgba.size() / kChannels;
	return static_cast<double>(lit) / static_cast<double>(pixels);
}

std::optional<Image> ReadPng(const std::filesystem::path& path) {
	int width = 0;
	int height = 0;
	int channels = 0;
	stbi_uc* pixels = stbi_load(path.string().c_str(), &width, &height, &channels, kChannels);
	if (pixels == nullptr) {
		return std::nullopt;
	}
	Image image{.width = width, .height = height};
	image.rgba.assign(pixels, pixels + static_cast<size_t>(width) * height * kChannels);
	stbi_image_free(pixels);
	return image;
}

bool WritePng(const std::filesystem::path& path, const Image& image) {
	std::error_code error;
	if (path.has_parent_path()) {
		std::filesystem::create_directories(path.parent_path(), error);
	}
	return stbi_write_png(
			   path.string().c_str(),
			   image.width,
			   image.height,
			   kChannels,
			   image.rgba.data(),
			   image.width * kChannels
		   )
		   != 0;
}

} // namespace render_images
