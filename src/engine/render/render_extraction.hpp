#pragma once

#include <flecs.h>

namespace engine::render {

// Registers the RenderFrame singleton, the OnStore system that clears it first thing, and the systems that fill it
// (views, lights, environment, draws, skins, materials, assets). RenderModule calls it before its other OnStore systems,
// so the clear runs first. None is Pausable: a paused world still draws what non-Pausable systems move.
void RegisterRenderExtraction(const flecs::world& world);

} // namespace engine::render
