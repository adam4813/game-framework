#pragma once

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <flecs.h>

#include "physics_types.hpp"

namespace engine::physics {

/// Singleton: the world's collision layers by name, index = layer (and bit: `LayerBit`). The physics module
/// pre-registers the five built-in layers at their `CollisionLayer` values; a game adds its own with
/// `RegisterCollisionLayer` or a level's `"singletons": {"collision_layers": [...]}`. Names compare case-insensitively.
struct CollisionLayers {
	std::vector<std::string> names;
};

/// Registers `name` as the next free layer and returns it, or returns the layer already registered under that name
/// (case-insensitively), so loading a level twice is harmless. Fails, logging the same message it returns, when
/// `name` isn't an identifier (a letter or `_`, then letters, digits or `_`) or all `kMaxCollisionLayers` are taken.
/// Also adds the name to `CollisionLayer`'s reflected constants, so the Explorer, the REST API and serialized
/// components show it. Call it outside a system (at module or scene setup, or from a level load).
std::expected<CollisionLayer, std::string> RegisterCollisionLayer(const flecs::world& world, std::string_view name);

/// The layer registered under `name` (case-insensitively), or nullopt.
[[nodiscard]] std::optional<CollisionLayer> FindCollisionLayer(const flecs::world& world, std::string_view name);

} // namespace engine::physics
