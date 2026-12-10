#pragma once

#include <span>

struct ImDrawData;

// Minimal Raylib <-> Dear ImGui bridge (vendored from the blacksmith prototype's rlImGui, adapted).
// Used by the RaylibBackend (the font atlas), the RaylibWindow (input) and the RaylibRenderer (drawing); requires a live
// ImGui context (ImGuiDebugUi) and an open window.
// Neither raylib nor ImGui types appear here so the header stays backend-agnostic.
namespace engine::platform::rlimgui {

// Uploads the ImGui font atlas as a Raylib texture. Call once after InitWindow.
void Setup();
void Shutdown();

// Queues this frame's mouse, keyboard and typed characters on ImGui's IO. Key and button states
// are sent as levels (ImGui drops unchanged ones), so state resyncs after the UI was hidden.
void QueueInput(std::span<const int> chars);

// Draws `draw_data` (one finished debug UI frame, RenderFrame::debug_ui) with rlgl, on top of whatever is in the
// batch. Null draws nothing.
void RenderDrawData(const ImDrawData* draw_data);

} // namespace engine::platform::rlimgui
