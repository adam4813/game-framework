#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <glm/glm.hpp>

#include "engine/core/core.hpp"
#include "engine/platform/gltf_clips.hpp"
#include "engine/platform/gltf_geometry.hpp"
#include "engine/platform/image_file.hpp"

// The old Platform has no calls left: every concern is in its own module (ADR 0001). The class, HeadlessPlatform and
// PlatformRef go next (#229); don't add to them. The texture sampler types below are still in use.
namespace engine::platform {

class Platform;

struct PlatformRef {
	Platform* ptr;
};

// How a texture is read between and past its texels. Default `int` underlying types: an image Asset's sampler is
// reflected, and the serializer reads 4 bytes for every enum.
enum class TextureFilter {
	Nearest,   // the nearest texel, no mip chain: low-res art stays crisp
	Linear,    // bilinear between the four nearest texels, no mip chain
	Mipmapped, // bilinear within the nearest mip level of a built mip chain, as a texture loaded from a file gets
};
enum class TextureWrap {
	Repeat, // past an edge the texture tiles
	Clamp,  // past an edge the edge texel stretches
};
struct TextureSampler {
	TextureFilter filter{TextureFilter::Nearest};
	TextureWrap wrap{TextureWrap::Repeat};

	bool operator==(const TextureSampler&) const = default;
};

class Platform {
public:
	virtual ~Platform() = default;
};

} // namespace engine::platform
