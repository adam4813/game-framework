#pragma once

#include <string>
#include <vector>

#include "assets_components.hpp"

namespace engine::assets {

/// Reads the name and duration of every animation in a .glb/.gltf file, in file order, without raylib or a GPU, so a
/// headless world knows a model's clips. A clip lasts until its last keyframe on any channel. A name is cut to 31
/// characters, as raylib's loader cuts it, so a clip is found by the same name on both sides; an unnamed clip has an
/// empty name. Empty when the file is missing, fails to parse, or holds no animations; the caller logs.
[[nodiscard]] std::vector<AnimationClip> LoadGltfClips(const std::string& path);

} // namespace engine::assets
