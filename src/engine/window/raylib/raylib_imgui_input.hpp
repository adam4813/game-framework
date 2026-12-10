#pragma once

#include <span>

namespace engine::window {

// The RaylibWindow's feed to imgui's platform binding (adapted from rlImGui): queues this Frame's mouse, keyboard and
// typed characters on ImGui's IO, so it needs a live ImGui context (debug::ImGuiDebugUi). Key and button states are sent
// as levels (ImGui drops unchanged ones), so state resyncs after the debug UI was hidden. Compiled only with
// ENGINE_DEBUG_UI.
void QueueImGuiInput(std::span<const int> chars);

} // namespace engine::window
