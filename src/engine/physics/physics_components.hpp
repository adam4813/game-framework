#pragma once

#include <memory>
#include <string>
#include <vector>

#include <flecs.h>
#include <glm/glm.hpp>

#include "physics_types.hpp"

namespace engine::physics {

// === PHYSICS COMPONENTS ===

/// Rigid body definition and behavior. Setting it again after the body exists updates the body (see the physics
/// README, "Changing a body after creation").
struct RigidBody {
	MotionType motion_type{MotionType::Dynamic};
	float mass{1.0F};
	float linear_damping{0.05F};
	float angular_damping{0.05F};
	float friction{0.5F};
	float restitution{0.3F};
	bool enable_ccd{false};
	bool use_gravity{true};
	float gravity_scale{1.0F};
	/// The layer raycasts and contact masks refer to.
	CollisionLayer layer{CollisionLayer::Default};
	/// The layers this body collides with (`LayerBit`s). Symmetric: two bodies collide only when each one's mask
	/// includes the other's layer. The default collides with every layer.
	uint32_t collision_mask{0xFFFFFFFF};

	bool operator==(const RigidBody&) const = default;
};

/// Collision shape for physics body. Setting a different one after the body exists recreates the body.
struct CollisionShape {
	ShapeType type{ShapeType::Box};
	glm::vec3 box_half_extents{0.5F, 0.5F, 0.5F};
	float sphere_radius{0.5F};
	float capsule_radius{0.5F};
	float capsule_height{1.0F};
	float cylinder_radius{0.5F};
	float cylinder_height{1.0F};
	glm::vec3 offset{0.0F};
	glm::quat rotation{1.0F, 0.0F, 0.0F, 0.0F};
	std::vector<ChildShape> compound_children;
	/// Model file (.glb/.gltf) whose triangles make a static `Mesh` shape. Read only when `type == Mesh`.
	/// Level JSON resolves it against the asset directory; C++ and script authors pass a resolved path.
	std::string mesh_path;

	bool operator==(const CollisionShape&) const = default;
};

/// Marks an entity as a walking character, paired with a capsule `CollisionShape` (an error without one, or with a
/// `RigidBody`). Backed by Jolt's `CharacterVirtual`. Defaults are Jolt's own.
struct CharacterBody {
	float max_slope_deg{50.0F};
	float step_height{0.4F};
	float stick_to_floor{0.5F};
	float mass{70.0F};
	/// The layer of the character's inner body, which raycasts filter on. Like every field here, read once, when the
	/// character is created; changing it later has no effect.
	CollisionLayer layer{CollisionLayer::Player};
	/// The layers the character collides with, with the same symmetric meaning as `RigidBody::collision_mask`. Read
	/// once, when the character is created.
	uint32_t collision_mask{0xFFFFFFFF};
	/// Give the character a kinematic inner body (the same capsule, on `layer`), so raycasts hit it, dynamic bodies
	/// bounce off it and other characters are blocked by it. Off: rays and characters pass through.
	bool inner_body{true};
	/// The most force (newtons) the character pushes a dynamic body it walks into with; the impulse per step is capped
	/// at this times the step. 0 (the default) pushes nothing: the body is an obstacle. Roughly, strength / (mass * g)
	/// is how heavy a resting body may be, in multiples of its weight, before the character can't shove it along the
	/// floor. Read once, when the character is created.
	float push_strength{0.0F};
};

/// Desired velocity, written by the game each frame. Only the part perpendicular to the character's up is used,
/// except under zero gravity, where the character moves freely at all of it. Without it the desired velocity is zero.
struct CharacterMove {
	glm::vec3 velocity{0.0F};
	/// One-shot jump request: the speed (m/s) along up the character leaves the ground at. The next step applies it
	/// when the character is grounded, then resets this to 0 (when it isn't grounded, or moves freely under zero
	/// gravity, the request is dropped). Set it for one Tick per jump.
	float jump_speed{0.0F};
};

/// The single acceleration an entity feels, which also defines its up (-normalize(acceleration), world Y when zero).
/// Without it an entity uses `PhysicsWorldConfig::gravity`. Only characters read it for now. A zero one gives a
/// character free movement (see `CharacterMove`).
struct Gravity {
	glm::vec3 acceleration{0.0F, -9.81F, 0.0F};
};

/// Runtime state of a character, written every frame for inspection.
struct CharacterState {
	bool grounded{false};
	flecs::entity_t ground_entity{0};
	glm::vec3 ground_normal{0.0F, 1.0F, 0.0F};
	glm::vec3 velocity{0.0F};
};

/// Velocity component tracked by physics (separate from engine::components::Velocity)
struct PhysicsVelocity {
	glm::vec3 linear{0.0F};
	glm::vec3 angular{0.0F};
};

/// Forces to apply to body (cleared each frame if clear_after_apply is true)
struct PhysicsForce {
	glm::vec3 force{0.0F};
	glm::vec3 torque{0.0F};
	bool clear_after_apply{true};
};

/// Impulse to apply immediately (consumed and removed after physics step)
struct PhysicsImpulse {
	glm::vec3 impulse{0.0F};
	glm::vec3 point{0.0F};
};

/// Direct velocity override (consumed and removed after physics step). Use to teleport a body's
/// velocity without applying a force or impulse — e.g. restoring saved state. The physics
/// module applies this to the Jolt body and removes the component the same frame.
struct PhysicsVelocityOverride {
	glm::vec3 linear{0.0F};
	glm::vec3 angular{0.0F};
};

/// Collision events for this entity (populated by physics system each frame)
struct CollisionEvents {
	std::vector<CollisionInfo> events;
};

// === TAG COMPONENTS ===

struct IsTrigger {};  // Body is a trigger volume
struct IsSleeping {}; // Body is sleeping

// === SINGLETON COMPONENTS ===

/// World-level physics configuration. Physics steps once per fixed Tick, so its rate is the fixed step's
/// (fixed_step::FixedStepConfig), not a field here.
struct PhysicsWorldConfig {
	glm::vec3 gravity{0.0F, -9.81F, 0.0F};
	bool enable_sleeping{true};
	bool show_debug_physics{false};
};

/// Backend pointer for external access (raycasting, etc.)
struct PhysicsBackendPtr {
	std::shared_ptr<class IPhysicsBackend> backend;
};

// === RELATIONSHIP COMPONENTS ===

/// Constraint between two bodies (used with flecs relationships)
struct PhysicsConstraint {
	ConstraintType type{ConstraintType::Fixed};
	glm::vec3 anchor_a{0.0F};
	glm::vec3 anchor_b{0.0F};
	glm::vec3 axis{0.0F, 1.0F, 0.0F};
	bool enable_limits{false};
	float min_limit{0.0F};
	float max_limit{0.0F};
};

} // namespace engine::physics
