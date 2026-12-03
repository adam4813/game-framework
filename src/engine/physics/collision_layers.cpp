#include "collision_layers.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <iterator>
#include <ranges>
#include <utility>

#include "engine/ecs/ecs.hpp"

namespace engine::physics {

namespace {

bool EqualsIgnoreCase(const std::string_view a, const std::string_view b) {
	return std::ranges::equal(a, b, [](const char x, const char y) {
		return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
	});
}

// A letter or '_', then letters, digits or '_': a name that works as a reflected constant and in a script string.
bool IsIdentifier(const std::string_view name) {
	if (name.empty()) return false;
	const auto is_start = [](const char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_'; };
	const auto is_rest = [&](const char c) { return is_start(c) || std::isdigit(static_cast<unsigned char>(c)) != 0; };
	return is_start(name.front()) && std::ranges::all_of(name.substr(1), is_rest);
}

std::unexpected<std::string> Fail(const flecs::world& world, std::string message) {
	ecs::Log(world).error("[Physics] {}", message);
	return std::unexpected{std::move(message)};
}

} // namespace

std::expected<CollisionLayer, std::string>
RegisterCollisionLayer(const flecs::world& world, const std::string_view name) {
	if (const auto existing = FindCollisionLayer(world, name)) return *existing;
	if (!IsIdentifier(name)) {
		return Fail(
			world,
			std::format(
				"Can't register collision layer '{}': a name is a letter or '_', then letters, digits or '_'",
				name
			)
		);
	}
	auto& layers = world.get_mut<CollisionLayers>();
	if (layers.names.size() >= kMaxCollisionLayers) {
		return Fail(
			world,
			std::format(
				"Can't register collision layer '{}': all {} layers are taken (collision masks are 32 bits)",
				name,
				kMaxCollisionLayers
			)
		);
	}
	const auto layer = static_cast<CollisionLayer>(layers.names.size());
	layers.names.emplace_back(name);
	world.component<CollisionLayer>().constant(layers.names.back().c_str(), layer);
	return layer;
}

std::optional<CollisionLayer> FindCollisionLayer(const flecs::world& world, const std::string_view name) {
	const auto* layers = world.try_get<CollisionLayers>();
	if (layers == nullptr) return std::nullopt;
	const auto it =
		std::ranges::find_if(layers->names, [&](const std::string& n) { return EqualsIgnoreCase(n, name); });
	if (it == layers->names.end()) return std::nullopt;
	return static_cast<CollisionLayer>(std::distance(layers->names.begin(), it));
}

} // namespace engine::physics
