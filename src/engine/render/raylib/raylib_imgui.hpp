#pragma once

#include <unordered_set>

struct ImDrawData;

namespace engine::render {

// Draws the debug UI's frame (RenderFrame::debug_ui) with rlgl, and keeps the GPU copies of the textures it uses, which
// the draw data asks it to create, update and free (adapted from rlImGui). It reads only the draw data, never ImGui's
// context, so it can outlive the debug UI. A second one can't take over a running
// debug UI, whose textures would still name the freed copies. Destroy it before the window closes. Compiled only with ENGINE_DEBUG_UI.
class RaylibImGui {
public:
	RaylibImGui() = default;
	~RaylibImGui();
	RaylibImGui(const RaylibImGui&) = delete;
	RaylibImGui& operator=(const RaylibImGui&) = delete;

	// Draws on top of whatever is in the batch. Null draws nothing.
	void Draw(const ImDrawData* draw_data);

private:
	void SyncTextures(const ImDrawData& draw_data);

	std::unordered_set<unsigned int> textures_; // GL texture ids
};

} // namespace engine::render
