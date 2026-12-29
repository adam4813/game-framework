#pragma once

#include <string>
#include <string_view>

#include <flecs.h>

namespace engine::core {

// Singleton: the directory asset paths resolve against (ResolveAsset), with no trailing slash. The WindowModule sets it
// from the Window, which knows where the platform keeps the game's files.
struct AssetRoot {
	std::string path{"."};
};

// Resolve a relative asset path to an absolute path by prefixing the AssetRoot. Empty paths stay empty. Every loader
// that takes an asset path (levels, tilemaps, scene setup, scripts) resolves it here.
[[nodiscard]] inline std::string ResolveAsset(const flecs::world& world, const std::string_view rel) {
	if (rel.empty()) {
		return {};
	}
	return world.get<AssetRoot>().path + "/" + std::string{rel};
}

} // namespace engine::core
