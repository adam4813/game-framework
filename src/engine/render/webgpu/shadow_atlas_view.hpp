#pragma once

#include <filesystem>
#include <memory>

#include <webgpu/webgpu_cpp.h>

#include "engine/gfx/gfx.hpp"

namespace engine::render {

// The debug UI's picture of the shadow atlas, with shadow_atlas_view.wgsl: a depth texture can't be shown as it is.
// Nothing is made until the first Draw.
class ShadowAtlasView {
public:
	ShadowAtlasView(gfx::Gpu gpu, std::filesystem::path shader_dir);

	// Redraws the picture from `atlas`, black for a null one and while the shader compiles.
	void Draw(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& atlas);
	// The picture, the same texture for good; null before the first Draw.
	[[nodiscard]] const wgpu::TextureView& Picture() const { return picture_; }

private:
	void Make();

	gfx::Gpu gpu_;
	std::filesystem::path shaderDir_;
	wgpu::TextureView picture_;
	wgpu::BindGroupLayout groupLayout_;
	std::unique_ptr<gfx::ShaderBuild> shader_;
	gfx::PipelineBuild pipeline_;
	bool started_{false}; // pipeline_ was
};

} // namespace engine::render
