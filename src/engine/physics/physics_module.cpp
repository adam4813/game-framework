#include "physics_module.hpp"

#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <flecs.h>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "collision_layers.hpp"
#include "engine/core/core.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/level/level.hpp"
#include "engine/scripting/scripting.hpp"
#include "engine/spatial/spatial.hpp"
#include "physics_components.hpp"
#include "physics_script_bindings.hpp"

namespace engine::physics {

namespace {
using json = nlohmann::json;

MotionType ParseMotionType(const std::string& s) {
	if (s == "static") return MotionType::Static;
	if (s == "kinematic") return MotionType::Kinematic;
	return MotionType::Dynamic;
}

ShapeType ParseShapeType(const std::string& s) {
	if (s == "sphere") return ShapeType::Sphere;
	if (s == "capsule") return ShapeType::Capsule;
	if (s == "cylinder") return ShapeType::Cylinder;
	if (s == "mesh") return ShapeType::Mesh;
	return ShapeType::Box;
}

// A registered layer by name, or nullopt after logging an error that names the layer and the entity.
std::optional<CollisionLayer> FindLayerOrLogError(const flecs::entity e, const std::string& name) {
	const auto layer = FindCollisionLayer(e.world(), name);
	if (!layer) {
		ecs::Log(e.world()).error(
			"[Physics] Unknown collision layer '{}' on entity '{}'; register it in the level's \"collision_layers\" "
			"singleton or with RegisterCollisionLayer",
			name,
			e.name().c_str()
		);
	}
	return layer;
}

// A `layer` field: a registered layer's name. Absent, or naming no layer (an error), keeps `fallback`.
CollisionLayer ParseCollisionLayer(const flecs::entity e, const json& j, const CollisionLayer fallback) {
	const auto it = j.find("layer");
	if (it == j.end()) return fallback;
	return FindLayerOrLogError(e, it->get<std::string>()).value_or(fallback);
}

// A `collision_mask` field: an array of registered layer names (`["Default", "Pickup"]`) or a raw bit mask. Absent
// keeps `fallback`; an unknown name is an error and adds no bit.
uint32_t ParseCollisionMask(const flecs::entity e, const json& j, const uint32_t fallback) {
	const auto it = j.find("collision_mask");
	if (it == j.end()) return fallback;
	if (it->is_number_unsigned()) return it->get<uint32_t>();
	if (!it->is_array()) return fallback;
	uint32_t mask = 0;
	for (const auto& name : *it) {
		if (const auto layer = FindLayerOrLogError(e, name.get<std::string>())) {
			mask |= LayerBit(*layer);
		}
	}
	return mask;
}

// Registers the level-loader factories for the physics components this module owns.
void RegisterPhysicsLevelLoaders(const flecs::world& world) {
	using core::JVec3;

	level::RegisterComponentLoader(world, "rigid_body", [](const flecs::entity e, const json& j) {
		RigidBody rb{};
		rb.motion_type = ParseMotionType(j.value("motion_type", std::string{"dynamic"}));
		rb.mass = j.value("mass", rb.mass);
		rb.linear_damping = j.value("linear_damping", rb.linear_damping);
		rb.angular_damping = j.value("angular_damping", rb.angular_damping);
		rb.friction = j.value("friction", rb.friction);
		rb.restitution = j.value("restitution", rb.restitution);
		rb.enable_ccd = j.value("enable_ccd", rb.enable_ccd);
		rb.use_gravity = j.value("use_gravity", rb.use_gravity);
		rb.gravity_scale = j.value("gravity_scale", rb.gravity_scale);
		rb.layer = ParseCollisionLayer(e, j, rb.layer);
		rb.collision_mask = ParseCollisionMask(e, j, rb.collision_mask);
		e.set<RigidBody>(rb);
	});
	level::RegisterComponentLoader(world, "collision_shape", [](const flecs::entity e, const json& j) {
		CollisionShape cs{};
		cs.type = ParseShapeType(j.value("type", std::string{"box"}));
		cs.box_half_extents = JVec3(j, "box_half_extents", cs.box_half_extents);
		cs.sphere_radius = j.value("sphere_radius", cs.sphere_radius);
		cs.capsule_radius = j.value("capsule_radius", cs.capsule_radius);
		cs.capsule_height = j.value("capsule_height", cs.capsule_height);
		cs.offset = JVec3(j, "offset", cs.offset);
		cs.mesh_path = j.value("mesh_path", std::string{});
		e.set<CollisionShape>(cs);
	});
	level::RegisterComponentLoader(world, "character_body", [](const flecs::entity e, const json& j) {
		CharacterBody body{};
		body.max_slope_deg = j.value("max_slope_deg", body.max_slope_deg);
		body.step_height = j.value("step_height", body.step_height);
		body.stick_to_floor = j.value("stick_to_floor", body.stick_to_floor);
		body.mass = j.value("mass", body.mass);
		body.layer = ParseCollisionLayer(e, j, body.layer);
		body.collision_mask = ParseCollisionMask(e, j, body.collision_mask);
		body.inner_body = j.value("inner_body", body.inner_body);
		body.push_strength = j.value("push_strength", body.push_strength);
		e.set<CharacterBody>(body);
	});
	level::RegisterComponentLoader(world, "gravity", [](const flecs::entity e, const json& j) {
		Gravity g{};
		g.acceleration = JVec3(j, "acceleration", g.acceleration);
		e.set<Gravity>(g);
	});
	level::RegisterComponentLoader(world, "physics_velocity", [](const flecs::entity e, const json& j) {
		PhysicsVelocity v{};
		v.linear = JVec3(j, "linear", v.linear);
		v.angular = JVec3(j, "angular", v.angular);
		e.set<PhysicsVelocity>(v);
	});

	// "collision_layers": ["Pickup", "Water"] registers game layers before the level's entities load (singletons load
	// first), so their `layer` and `collision_mask` fields can name them.
	level::RegisterSingletonLoader(world, "collision_layers", [](const flecs::world& w, const json& j) {
		if (!j.is_array()) {
			ecs::Log(w).error("[Physics] \"collision_layers\" must be an array of layer names");
			return;
		}
		for (const auto& name : j) {
			if (!name.is_string()) {
				ecs::Log(w).error("[Physics] \"collision_layers\" entry {} is not a layer name", name.dump());
				continue;
			}
			std::ignore = RegisterCollisionLayer(w, name.get<std::string>()); // a failure logs its reason
		}
	});
	level::RegisterSingletonLoader(world, "physics_world", [](const flecs::world& w, const json& j) {
		auto cfg = w.has<PhysicsWorldConfig>() ? w.get<PhysicsWorldConfig>() : PhysicsWorldConfig{};
		cfg.gravity = JVec3(j, "gravity", cfg.gravity);
		w.set<PhysicsWorldConfig>(cfg);
	});
}
} // namespace

PhysicsModule::PhysicsModule(flecs::world& world) {
	world.import<core::CoreModule>();       // the vec3 and quat the physics components reflect
	world.import<spatial::SpatialModule>(); // Transform, which rigid bodies read
	// Ensure PhysicsWorldConfig singleton exists
	world.component<PhysicsWorldConfig>();
	world.component<PhysicsConfig>();
	if (!world.has<PhysicsWorldConfig>()) {
		world.set<PhysicsWorldConfig>({});
		world.set<PhysicsConfig>({});
	}

	// === Reflection ===
	world.component<PhysicsImpulse>().member<glm::vec3>("impulse").member<glm::vec3>("point");
	// The registry starts with the built-in layers, at their CollisionLayer values; registering each also adds it to
	// CollisionLayer's reflected constants. A game's own layers follow (collision_layers.hpp).
	world.component<CollisionLayer>();
	world.component<CollisionLayers>();
	if (!world.has<CollisionLayers>()) {
		world.set<CollisionLayers>({});
		for (const auto& [name, layer] : kCollisionLayerNames) {
			std::ignore = RegisterCollisionLayer(world, name);
		}
	}
	world.component<MotionType>()
		.constant("Static", MotionType::Static)
		.constant("Kinematic", MotionType::Kinematic)
		.constant("Dynamic", MotionType::Dynamic);
	world.component<RigidBody>()
		.member(&RigidBody::motion_type, "motion_type")
		.member(&RigidBody::mass, "mass")
		.member(&RigidBody::linear_damping, "linear_damping")
		.member(&RigidBody::angular_damping, "angular_damping")
		.member(&RigidBody::friction, "friction")
		.member(&RigidBody::restitution, "restitution")
		.member(&RigidBody::enable_ccd, "enable_ccd")
		.member(&RigidBody::use_gravity, "use_gravity")
		.member(&RigidBody::gravity_scale, "gravity_scale")
		.member(&RigidBody::layer, "layer")
		.member(&RigidBody::collision_mask, "collision_mask");
	// The backend writes a rigid body's WorldTransform, so TransformPropagation must not. The tag comes with every
	// RigidBody in the same change; With doesn't take it away again, so the observer does.
	world.component<RigidBody>().add(flecs::With, world.component<spatial::WorldTransformOwned>());
	std::ignore = world.observer<const RigidBody>("ReleaseWorldTransform")
					  .event(flecs::OnRemove)
					  .each([](const flecs::entity e, const RigidBody&) { e.remove<spatial::WorldTransformOwned>(); });
	world.component<ShapeType>()
		.constant("Box", ShapeType::Box)
		.constant("Sphere", ShapeType::Sphere)
		.constant("Capsule", ShapeType::Capsule)
		.constant("Cylinder", ShapeType::Cylinder)
		.constant("ConvexHull", ShapeType::ConvexHull)
		.constant("Mesh", ShapeType::Mesh)
		.constant("Compound", ShapeType::Compound);
	world.component<CollisionShape>()
		.member(&CollisionShape::type, "type")
		.member(&CollisionShape::offset, "offset")
		.member(&CollisionShape::mesh_path, "mesh_path");
	world.component<CharacterBody>()
		.member(&CharacterBody::max_slope_deg, "max_slope_deg")
		.member(&CharacterBody::step_height, "step_height")
		.member(&CharacterBody::stick_to_floor, "stick_to_floor")
		.member(&CharacterBody::mass, "mass")
		.member(&CharacterBody::layer, "layer")
		.member(&CharacterBody::collision_mask, "collision_mask")
		.member(&CharacterBody::inner_body, "inner_body")
		.member(&CharacterBody::push_strength, "push_strength");
	// CharacterState comes with every CharacterBody, so no observer has to add it mid-iteration.
	world.component<CharacterBody>().add(flecs::With, world.component<CharacterState>());
	world.component<CharacterMove>()
		.member(&CharacterMove::velocity, "velocity")
		.member(&CharacterMove::jump_speed, "jump_speed");
	world.component<Gravity>().member(&Gravity::acceleration, "acceleration");
	world.component<CharacterState>()
		.member(&CharacterState::grounded, "grounded")
		.member(&CharacterState::ground_entity, "ground_entity")
		.member(&CharacterState::ground_normal, "ground_normal")
		.member(&CharacterState::velocity, "velocity");
	world.component<PhysicsVelocity>()
		.member(&PhysicsVelocity::linear, "linear")
		.member(&PhysicsVelocity::angular, "angular");
	world.component<PhysicsForce>()
		.member(&PhysicsForce::force, "force")
		.member(&PhysicsForce::torque, "torque")
		.member(&PhysicsForce::clear_after_apply, "clear_after_apply");
	world.component<PhysicsVelocityOverride>()
		.member(&PhysicsVelocityOverride::linear, "linear")
		.member(&PhysicsVelocityOverride::angular, "angular");
	// Tags and event components — no meta members, but must be explicitly registered so
	// queries and observers using them never attempt implicit registration during world fini.
	world.component<CollisionEvents>();
	world.component<IsTrigger>();
	world.component<IsSleeping>();

	// === Scripting ===
	scripting::RegisterComponentForScripts(world, world.component<PhysicsImpulse>());
	scripting::RegisterComponentForScripts(world, world.component<RigidBody>());
	scripting::RegisterComponentForScripts(world, world.component<CollisionShape>());
	scripting::RegisterComponentForScripts(world, world.component<CharacterBody>());
	scripting::RegisterComponentForScripts(world, world.component<CharacterMove>());
	scripting::RegisterComponentForScripts(world, world.component<Gravity>());
	scripting::RegisterComponentForScripts(world, world.component<CharacterState>());
	scripting::RegisterComponentForScripts(world, world.component<PhysicsVelocity>());
	scripting::RegisterComponentForScripts(world, world.component<PhysicsForce>());
	scripting::RegisterComponentForScripts(world, world.component<PhysicsVelocityOverride>());

	// Reflected enums bind to scripts as ints, so expose ShapeType's values as `Shape_*` constants.
	constexpr std::pair<const char*, ShapeType> k_shape_types[] = {
		{"Shape_Box", ShapeType::Box},
		{"Shape_Sphere", ShapeType::Sphere},
		{"Shape_Capsule", ShapeType::Capsule},
		{"Shape_Cylinder", ShapeType::Cylinder},
		{"Shape_ConvexHull", ShapeType::ConvexHull},
		{"Shape_Mesh", ShapeType::Mesh},
		{"Shape_Compound", ShapeType::Compound},
	};
	std::vector<scripting::ScriptConstant> shape_constants;
	for (const auto& [name, type] : k_shape_types) {
		shape_constants.push_back(
			{.name = name,
			 .type = scripting::ScriptValueType::MakeInt(),
			 .value_str = std::to_string(static_cast<int>(type))}
		);
	}
	scripting::RegisterGlobalConstantsForScripts(world, std::move(shape_constants));
	scripting::RegisterEnumConstantsForScripts<MotionType>(
		world,
		"Motion",
		{{"Static", MotionType::Static}, {"Kinematic", MotionType::Kinematic}, {"Dynamic", MotionType::Dynamic}}
	);
	RegisterPhysicsScriptBindings(world);

	// === Level loader ===
	RegisterPhysicsLevelLoaders(world);

	ecs::Log(world).info("[PhysicsModule] Initialized core physics");
}

} // namespace engine::physics
