#pragma once

#include <filesystem>
#include <memory>
#include <string_view>

#include <spdlog/spdlog.h>

#include "engine/gfx/gfx.hpp"

namespace engine::render {

// Starts compiling the engine's shader `file`, for a step that has one of its own. Null when it can't be read, which is
// logged with `without`: what the picture then lacks.
[[nodiscard]] inline std::unique_ptr<gfx::ShaderBuild> LoadShader(
	const gfx::Gpu& gpu,
	const std::filesystem::path& shader_dir,
	const std::string_view file,
	const std::string_view without
) {
	gfx::ShaderSource source;
	if (auto loaded = source.AppendFile(shader_dir / file); !loaded) {
		spdlog::error("[render] {}; {}", loaded.error(), without);
		return nullptr;
	}
	return std::make_unique<gfx::ShaderBuild>(gpu, source, file);
}

} // namespace engine::render
