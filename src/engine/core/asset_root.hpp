#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace engine::core {

// Singleton: the directory asset paths resolve against (ResolvePath), with no trailing slash. The WindowModule sets it
// from the Window, which knows where the platform keeps the game's files.
struct AssetRoot {
	std::string path{"."};
};

// The file `path` names: a relative path is under `root`. An absolute path, or one already resolved against `root`, comes
// back unchanged, and an empty one stays empty. The Load functions (assets::LoadTexture, level::LoadLevel, ...) resolve
// the path they're given; call this to open a file yourself: `ResolvePath(world.get<AssetRoot>(), "data/crops.json")`.
[[nodiscard]] inline std::string ResolvePath(const AssetRoot& root, const std::string_view path) {
	if (path.empty() || std::filesystem::path{path}.is_absolute() || path.starts_with(root.path + "/")) {
		return std::string{path};
	}
	return root.path + "/" + std::string{path};
}

} // namespace engine::core
