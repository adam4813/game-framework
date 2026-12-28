#ifdef ENGINE_DEBUG_UI

#include "webgpu_imgui.hpp"

#include <utility>

#include <imgui.h>
#include <imgui_impl_wgpu.h>

#include "engine/debug/imgui/imgui_debug_ui.hpp"

namespace engine::render {

namespace {

void ShutDownBinding() {
	if (ImGui::GetCurrentContext() != nullptr && ImGui::GetIO().BackendRendererUserData != nullptr) {
		ImGui_ImplWGPU_Shutdown();
	}
}

} // namespace

WebGpuImGui::WebGpuImGui(wgpu::Device device, const wgpu::TextureFormat target_format) :
		device_(std::move(device)), targetFormat_(target_format) {}

WebGpuImGui::~WebGpuImGui() { ShutDownBinding(); }

void WebGpuImGui::Draw(const ImDrawData* draw_data, const wgpu::RenderPassEncoder& pass) {
	if (draw_data == nullptr) {
		return;
	}
	if (ImGui::GetIO().BackendRendererUserData == nullptr) {
		ImGui_ImplWGPU_InitInfo info;
		info.Device = device_.Get();
		info.RenderTargetFormat = static_cast<WGPUTextureFormat>(targetFormat_);
		ImGui_ImplWGPU_Init(&info);
		debug::OnImGuiShutdown(ShutDownBinding);
	}
	ImGui_ImplWGPU_NewFrame(); // makes the pipeline the first time
	// The binding marks the draw data's texture requests done as it uploads them, as the raylib drawer does; nothing
	// else in the draw data changes.
	ImGui_ImplWGPU_RenderDrawData(const_cast<ImDrawData*>(draw_data), pass.Get());
}

} // namespace engine::render

#endif // ENGINE_DEBUG_UI
