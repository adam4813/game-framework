#include <cstring>
#include <string>

#include <raylib.h>

#include "engine/platform/image_file.hpp"

namespace engine::platform {

// raylib's LoadImage decodes on the CPU only (stb_image and friends), so it works in a headless world too.
std::optional<DecodedImage> DecodeImageFile(const std::string_view path) {
	const std::string file{path};
	if (file.empty() || !::FileExists(file.c_str())) {
		return std::nullopt;
	}
	::Image image = ::LoadImage(file.c_str());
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

} // namespace engine::platform
