// PROTOTYPE (render-pipeline map, ticket "HDR look"): throwaway, never merged.
// An RGBA16F scene target behind the raylib backend's 3D pass, with switchable tone curves, exposure, bloom and
// resolve, tuned live from an imgui panel, to judge phase 3's HDR look on the real games.
#pragma once

#include <raylib.h>

namespace engine::platform::hdrproto {

void Init(int canvas_width, int canvas_height);
void Shutdown();

// Called with the canvas bound, before raylib's BeginMode3D: switches to the HDR target and clears it.
void BeginScene(Color clear);
// Called after raylib's EndMode3D: resolves, blooms and tone maps into the canvas, and leaves the canvas bound.
void EndScene(const RenderTexture2D& canvas);

// The 3D pass's target size (the canvas, times 2 when supersampled).
int SceneWidth();
int SceneHeight();
float SceneScale();

// Uploads the uniforms hdr_curves.glsl and lighting.glsl read, to a lit program.
void BindLit(const Shader& shader);

void DrawPanel();

} // namespace engine::platform::hdrproto
