#pragma once

#include <filesystem>
#include <memory>

#include <webgpu/webgpu_cpp.h>

#include "engine/gfx/gfx.hpp"

namespace engine::render {

// Clears one tile of the shadow atlas in a pass that keeps the others, with shadow_clear.wgsl.
class ShadowClear {
public:
	ShadowClear(const gfx::Gpu& gpu, const std::filesystem::path& shader_dir);

	// Whether Draw may be called: false while the shader is still compiling, and for good when it failed.
	[[nodiscard]] bool Ready();

	// Clears the pass's viewport. The pass draws depth alone, at one sample a pixel.
	void Draw(const wgpu::RenderPassEncoder& pass) const;

private:
	gfx::Gpu gpu_;
	std::unique_ptr<gfx::ShaderBuild> shader_;
	gfx::PipelineBuild pipeline_;
	bool started_{false}; // pipeline_ is made, which waits for the shader
};

} // namespace engine::render
