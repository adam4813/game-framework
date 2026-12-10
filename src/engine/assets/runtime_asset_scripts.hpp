#pragma once

#include <flecs.h>

namespace engine::assets {

// Gives scripts the runtime Asset API as methods on Entity: `CreateImage` and `CreateMesh` on the entity that owns the
// new Asset (OwnedBy), and `UpdateImage`, `UpdateMeshUVs`, `UpdateMeshColors`, `UpdateMesh` and `DestroyAsset` on the
// Asset. They check sizes and indices, which the C++ API leaves to its caller. No-op without a script backend.
void RegisterRuntimeAssetScripts(const flecs::world& world);

} // namespace engine::assets
