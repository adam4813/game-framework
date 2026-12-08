#pragma once

#include <flecs.h>

namespace engine::tilemap {

// Bakes a Tilemap's tile grid into a runtime mesh Asset (assets::CreateMesh) the tilemap points at through
// render::UseMesh. The tilemap made the Asset, so it destroys it: when the grid is baked again and when the Tilemap
// goes. This module owns geometry generation only; it never issues draw calls, so tilemap state stays isolated from
// rendering.
class TilemapMeshBuilder {
public:
	// Register the tilemap mesh-building observers with Flecs.
	static void Register(const flecs::world& world);
};

} // namespace engine::tilemap
