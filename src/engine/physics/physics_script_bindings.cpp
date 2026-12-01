#include "physics_script_bindings.hpp"

#include <array>
#include <initializer_list>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "engine/scripting/scripting.hpp"
#include "physics_queries.hpp"
#include "physics_types.hpp"

namespace engine::physics {

namespace {
using scripting::ScriptCallContext;
using scripting::ScriptEntityRef;
using scripting::ScriptMethodParam;
using scripting::ScriptValueType;

// Script mirror of RaycastResult. `hit` makes a miss a value (scripts have no optional); on a miss the rest is zero and
// `entity` is the null Entity.
struct ScriptRaycastHit {
	bool hit{false};
	ScriptEntityRef entity{flecs::entity{}};
	glm::vec3 point{0.0F};
	glm::vec3 normal{0.0F};
	float distance{0.0F};
};

// Script mirror of RaycastFilter: one entity to ignore (the null Entity ignores nothing) instead of a span.
struct ScriptRaycastFilter {
	uint32_t layer_mask{kDefaultRaycastMask};
	ScriptEntityRef ignore{flecs::entity{}};
};

ScriptRaycastHit ToScriptHit(const flecs::world& world, const RaycastResult& result) {
	return {
		.hit = true,
		.entity = ScriptEntityRef{world.entity(result.entity)},
		.point = result.hit_point,
		.normal = result.normal,
		.distance = result.distance
	};
}

const glm::vec3& Vec3Arg(const ScriptCallContext& ctx, const int index) {
	return *static_cast<const glm::vec3*>(ctx.GetArgObject(index));
}

// The ray argument the casts share: (origin, direction, max_distance) as arguments 0-2.
Ray RayArgs(const ScriptCallContext& ctx) {
	return {.origin = Vec3Arg(ctx, 0), .direction = Vec3Arg(ctx, 1), .max_distance = ctx.GetArgFloat(2)};
}

// The filter argument at `index`. Its ignored entity lives in `ignore`, which must outlive the returned filter.
RaycastFilter FilterArg(const ScriptCallContext& ctx, const int index, std::array<flecs::entity_t, 1>& ignore) {
	const auto& script_filter = *static_cast<const ScriptRaycastFilter*>(ctx.GetArgObject(index));
	ignore[0] = script_filter.ignore.GetEntity().id();
	return {
		.layer_mask = script_filter.layer_mask,
		.ignore = ignore[0] != 0 ? std::span<const flecs::entity_t>{ignore} : std::span<const flecs::entity_t>{}
	};
}

// Hands a closest-hit query's result to the script.
void ReturnHit(ScriptCallContext& ctx, const flecs::world& world, const std::optional<RaycastResult>& hit) {
	new (ctx.GetReturnObjectLocation()) ScriptRaycastHit{hit ? ToScriptHit(world, *hit) : ScriptRaycastHit{}};
}

// Hands an overlap's entities to the script as an array<Entity>.
void ReturnEntities(ScriptCallContext& ctx, const flecs::world& world, const std::vector<flecs::entity_t>& ids) {
	std::vector<ScriptEntityRef> entities;
	entities.reserve(ids.size());
	for (const flecs::entity_t id : ids) {
		entities.emplace_back(world.entity(id));
	}
	ctx.SetReturnArray(world.component<ScriptEntityRef>().id(), entities.data(), entities.size());
}

ScriptMethodParam Vec3Param(const flecs::world& world, const char* name) {
	return {.type = ScriptValueType::MakeObject(world.component<glm::vec3>()), .by_reference = true, .name = name};
}

ScriptMethodParam FloatParam(const char* name) {
	return {.type = ScriptValueType::MakeFloat(), .by_reference = false, .name = name};
}

ScriptMethodParam FilterParam(const flecs::world& world) {
	return {
		.type = ScriptValueType::MakeObject(world.component<ScriptRaycastFilter>()),
		.by_reference = true,
		.name = "filter"
	};
}

// (origin, direction, max_distance, <sizes...>, filter): the casts' parameters.
std::vector<ScriptMethodParam>
CastParams(const flecs::world& world, const std::initializer_list<const char*> sizes = {}) {
	std::vector<ScriptMethodParam> params{
		Vec3Param(world, "origin"),
		Vec3Param(world, "direction"),
		FloatParam("max_distance")
	};
	for (const char* size : sizes) {
		params.push_back(FloatParam(size));
	}
	params.push_back(FilterParam(world));
	return params;
}

void RegisterCasts(const flecs::world& world) {
	const auto hit_type = ScriptValueType::MakeObject(world.component<ScriptRaycastHit>());
	scripting::RegisterGlobalFunctionForScripts(
		world,
		{.name = "Raycast", .return_type = hit_type, .params = CastParams(world)},
		[](ScriptCallContext& ctx, const flecs::world& w) {
			std::array<flecs::entity_t, 1> ignore{};
			ReturnHit(ctx, w, Raycast(w, RayArgs(ctx), FilterArg(ctx, 3, ignore)));
		}
	);
	scripting::RegisterGlobalFunctionForScripts(
		world,
		{.name = "RaycastAll",
		 .return_type = ScriptValueType::MakeArray(world.component<ScriptRaycastHit>()),
		 .params = CastParams(world)},
		[](ScriptCallContext& ctx, const flecs::world& w) {
			std::array<flecs::entity_t, 1> ignore{};
			const auto results = RaycastAll(w, RayArgs(ctx), FilterArg(ctx, 3, ignore));
			std::vector<ScriptRaycastHit> hits;
			hits.reserve(results.size());
			for (const RaycastResult& result : results) {
				hits.push_back(ToScriptHit(w, result));
			}
			ctx.SetReturnArray(w.component<ScriptRaycastHit>().id(), hits.data(), hits.size());
		}
	);
	scripting::RegisterGlobalFunctionForScripts(
		world,
		{.name = "SphereCast", .return_type = hit_type, .params = CastParams(world, {"radius"})},
		[](ScriptCallContext& ctx, const flecs::world& w) {
			std::array<flecs::entity_t, 1> ignore{};
			ReturnHit(ctx, w, SphereCast(w, RayArgs(ctx), ctx.GetArgFloat(3), FilterArg(ctx, 4, ignore)));
		}
	);
	scripting::RegisterGlobalFunctionForScripts(
		world,
		{.name = "CapsuleCast", .return_type = hit_type, .params = CastParams(world, {"radius", "height"})},
		[](ScriptCallContext& ctx, const flecs::world& w) {
			std::array<flecs::entity_t, 1> ignore{};
			const auto hit =
				CapsuleCast(w, RayArgs(ctx), ctx.GetArgFloat(3), ctx.GetArgFloat(4), FilterArg(ctx, 5, ignore));
			ReturnHit(ctx, w, hit);
		}
	);
}

void RegisterOverlaps(const flecs::world& world) {
	const auto entities_type = ScriptValueType::MakeArray(world.component<ScriptEntityRef>());
	scripting::RegisterGlobalFunctionForScripts(
		world,
		{.name = "OverlapSphere",
		 .return_type = entities_type,
		 .params = {Vec3Param(world, "center"), FloatParam("radius"), FilterParam(world)}},
		[](ScriptCallContext& ctx, const flecs::world& w) {
			std::array<flecs::entity_t, 1> ignore{};
			ReturnEntities(ctx, w, OverlapSphere(w, Vec3Arg(ctx, 0), ctx.GetArgFloat(1), FilterArg(ctx, 2, ignore)));
		}
	);
	scripting::RegisterGlobalFunctionForScripts(
		world,
		{.name = "OverlapCapsule",
		 .return_type = entities_type,
		 .params = {Vec3Param(world, "center"), FloatParam("radius"), FloatParam("height"), FilterParam(world)}},
		[](ScriptCallContext& ctx, const flecs::world& w) {
			std::array<flecs::entity_t, 1> ignore{};
			const auto ids =
				OverlapCapsule(w, Vec3Arg(ctx, 0), ctx.GetArgFloat(1), ctx.GetArgFloat(2), FilterArg(ctx, 3, ignore));
			ReturnEntities(ctx, w, ids);
		}
	);
	// Axis-aligned: scripts have no quaternion type to turn the box with.
	scripting::RegisterGlobalFunctionForScripts(
		world,
		{.name = "OverlapBox",
		 .return_type = entities_type,
		 .params = {Vec3Param(world, "center"), Vec3Param(world, "half_extents"), FilterParam(world)}},
		[](ScriptCallContext& ctx, const flecs::world& w) {
			std::array<flecs::entity_t, 1> ignore{};
			const glm::quat identity{1.0F, 0.0F, 0.0F, 0.0F};
			ReturnEntities(
				ctx,
				w,
				OverlapBox(w, Vec3Arg(ctx, 0), Vec3Arg(ctx, 1), identity, FilterArg(ctx, 2, ignore))
			);
		}
	);
}

void RegisterLayerConstants(const flecs::world& world) {
	std::vector<scripting::ScriptConstant> constants;
	for (const auto& [json, reflected, layer] : kCollisionLayerNames) {
		constants.push_back(
			{.name = std::string{"Layer_"} + reflected,
			 .type = ScriptValueType::MakeInt(),
			 .value_str = std::to_string(static_cast<int>(layer))}
		);
	}
	scripting::RegisterGlobalConstantsForScripts(world, std::move(constants));
}
} // namespace

void RegisterPhysicsScriptBindings(const flecs::world& world) {
	// The value types hold an Entity, which the backend reflects; without a backend there is nothing to bind to.
	if (!world.has<scripting::ScriptBackendSingleton>()) return;

	world.component<ScriptRaycastHit>("RaycastHit")
		.member("hit", &ScriptRaycastHit::hit)
		.member("entity", &ScriptRaycastHit::entity)
		.member("point", &ScriptRaycastHit::point)
		.member("normal", &ScriptRaycastHit::normal)
		.member("distance", &ScriptRaycastHit::distance);
	world.component<ScriptRaycastFilter>("RaycastFilter")
		.member("layer_mask", &ScriptRaycastFilter::layer_mask)
		.member("ignore", &ScriptRaycastFilter::ignore);
	scripting::RegisterValueTypeForScripts(world, world.component<ScriptRaycastHit>());
	scripting::RegisterValueTypeForScripts(world, world.component<ScriptRaycastFilter>());

	RegisterCasts(world);
	RegisterOverlaps(world);
	RegisterLayerConstants(world);
}

} // namespace engine::physics
