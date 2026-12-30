#pragma once

namespace engine::ecs {

// Engine-defined pipeline phase: runs after all flecs::OnStore systems complete.
// Use this phase (via `.kind<ecs::OnUI>()`) to push 2D overlays onto the Frame's one 2D list (draw2d::DrawList): a
// scene's DrawUI and the path debug draw push here. Nothing draws in 2D directly. UI *layout* runs in PreUpdate, UI
// *interaction* in OnUpdate and the UI's own draw commands are built in PreStore, so input is consumed before
// InputResetFrameState clears it.
struct OnUI {};

// Engine-defined pipeline phase: runs after OnUI. The UI module's one flush draws the 2D list here, after every OnUI
// system has pushed onto it. Push onto the list in OnUI, not here.
struct OnUIFlush {};

// Engine-defined pipeline phase: runs after OnUIFlush. The engine renders the debug UI
// (debug::IDebugUiBackend) here, on top of the scene and the 2D UI. Panels themselves don't need this
// phase — they can call widgets from any phase up to OnUpdate (see IDebugUiBackend).
struct OnDebugUI {};

} // namespace engine::ecs
