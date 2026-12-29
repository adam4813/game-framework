#pragma once

#include <webgpu/webgpu_cpp.h>

#include "engine/debug/debug_ui_backend.hpp"

struct ImDrawData;

namespace engine::render {

// Draws the debug UI's frame (RenderFrame::debug_ui) through imgui_impl_wgpu, which keeps the GPU copies of the
// textures the draw data asks for. The binding starts with the first frame to draw, since ImGui's context comes after
// the Renderer, and shuts down with that context (debug::OnImGuiShutdown) or with this, whichever goes first. Compiled
// only with ENGINE_DEBUG_UI.
class WebGpuImGui {
public:
	WebGpuImGui(wgpu::Device device, wgpu::TextureFormat target_format);
	~WebGpuImGui();
	WebGpuImGui(const WebGpuImGui&) = delete;
	WebGpuImGui& operator=(const WebGpuImGui&) = delete;

	// Whether `draw_data` (null for none) shows `image`, so its picture has to be made.
	[[nodiscard]] static bool Shows(const ImDrawData* draw_data, debug::DebugImage image);

	// Draws into `pass`, whose target has the format given at construction, on top of what it holds. Null draws nothing.
	// `shadow_atlas` is DebugImage::ShadowAtlas's picture, needed when the draw data shows it.
	void Draw(const ImDrawData* draw_data, const wgpu::RenderPassEncoder& pass, const wgpu::TextureView& shadow_atlas);

private:
	wgpu::Device device_;
	wgpu::TextureFormat targetFormat_;
};

} // namespace engine::render
