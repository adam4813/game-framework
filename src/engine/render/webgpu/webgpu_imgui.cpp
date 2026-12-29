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

// Points every command of `draw_data` that shows texture `from` at `to`.
void ReplaceTexture(const ImDrawData& draw_data, const ImTextureID from, const ImTextureID to) {
	for (ImDrawList* list : draw_data.CmdLists) {
		for (ImDrawCmd& command : list->CmdBuffer) {
			if (command.TexRef._TexData == nullptr && command.TexRef._TexID == from) command.TexRef = ImTextureRef(to);
		}
	}
}

} // namespace

bool WebGpuImGui::Shows(const ImDrawData* draw_data, const debug::DebugImage image) {
	if (draw_data == nullptr) return false;
	for (const ImDrawList* list : draw_data->CmdLists) {
		for (const ImDrawCmd& command : list->CmdBuffer) {
			if (command.TexRef._TexData == nullptr && command.TexRef._TexID == static_cast<ImTextureID>(image))
				return true;
		}
	}
	return false;
}

WebGpuImGui::WebGpuImGui(wgpu::Device device, const wgpu::TextureFormat target_format) :
		device_(std::move(device)), targetFormat_(target_format) {}

WebGpuImGui::~WebGpuImGui() { ShutDownBinding(); }

void WebGpuImGui::Draw(
	const ImDrawData* draw_data,
	const wgpu::RenderPassEncoder& pass,
	const wgpu::TextureView& shadow_atlas
) {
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
	constexpr auto kPlaceholder = static_cast<ImTextureID>(debug::DebugImage::ShadowAtlas);
	const auto picture = reinterpret_cast<ImTextureID>(shadow_atlas.Get());
	if (shadow_atlas) ReplaceTexture(*draw_data, kPlaceholder, picture);
	// The binding marks the draw data's texture requests done as it uploads them.
	ImGui_ImplWGPU_RenderDrawData(const_cast<ImDrawData*>(draw_data), pass.Get());
	if (shadow_atlas) ReplaceTexture(*draw_data, picture, kPlaceholder); // a new Renderer may draw it again
}

} // namespace engine::render

#endif // ENGINE_DEBUG_UI
