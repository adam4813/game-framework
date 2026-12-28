#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <flecs.h>
#include <glm/glm.hpp>

#include "engine/physics/physics_components.hpp"
#include "engine/physics/physics_types.hpp"
#include "jolt_debug_config.hpp"

// Forward declarations for Jolt
namespace JPH {
class PhysicsSystem;
class TempAllocatorImpl;
class JobSystemThreadPool;
class BroadPhaseLayerInterface;
class ObjectVsBroadPhaseLayerFilter;
class ObjectLayerPairFilter;
class BodyID;
class ContactListener;
class CharacterContactListener;
class CharacterVsCharacterCollisionSimple;
} // namespace JPH

namespace engine::physics {

/// What the contact listeners need to know about one body or character to apply the mask rule.
struct CollisionFilter {
	uint32_t layer_bit{0xFFFFFFFFU}; // LayerBit of the entity's CollisionLayer
	uint32_t mask{0xFFFFFFFFU};
};
using CollisionFilterTable = std::unordered_map<flecs::entity_t, CollisionFilter>;

class JoltDebugRendererAdapter;
struct CharacterRecord; // defined in jolt_backend.cpp
struct MeshShapeCache;  // defined in jolt_backend.cpp so this header needs no Jolt shape types

/// Concrete Jolt Physics System implementation
class JoltBackend {
public:
	explicit JoltBackend(const PhysicsConfig& config);
	~JoltBackend();

	JoltBackend(const JoltBackend&) = delete;
	JoltBackend& operator=(const JoltBackend&) = delete;
	JoltBackend(JoltBackend&&) = delete;
	JoltBackend& operator=(JoltBackend&&) = delete;

	/// Initialize the physics system
	bool Initialize();

	/// Shutdown the physics system
	void Shutdown();

	/// Set world gravity
	void SetGravity(const glm::vec3& gravity) const;

	/// Get world gravity
	[[nodiscard]] glm::vec3 GetGravity() const;

	/// Step the physics simulation
	void StepSimulation(float delta_time) const;

	/// Create the entity's body, or bring an existing one up to date. `entity_name` only labels errors.
	/// - No body yet: creates one at `transform`. A shape that cannot be built (an unreadable mesh file, a mesh on a
	///   non-static body, a convex hull with no vertices) logs an error naming the entity and creates no body.
	/// - Same `body` and `shape` as last applied: does nothing, so repeated sets during a scene load are free.
	/// - A changed `shape`, or a body created static becoming kinematic or dynamic: recreates the body where it is now,
	///   keeping its velocity. If the new shape cannot be built, the error is logged once and the old body keeps its
	///   shape (and stays static if it was created static) but takes the rest of `body`.
	/// - Any other `body` change, including a body created kinematic or dynamic going static and back: updates the body
	///   in place.
	/// `transform` is ignored once the body exists; a teleport goes through `SetBodyTransform`.
	void SyncBodyToBackend(
		flecs::entity_t entity,
		std::string_view entity_name,
		const PhysicsTransform& transform,
		const RigidBody& body,
		const CollisionShape& shape
	);

	/// Whether a static mesh shape is cached for the model file at `path`.
	[[nodiscard]] bool HasMeshShape(const std::string& path) const;

	/// Builds and caches the static mesh shape for the model file at `path` from its triangles, which a `Mesh`
	/// `CollisionShape` naming that path then uses. The module feeds it the mesh Asset's positions and indices before a
	/// body needs it. False (logged when Jolt refuses) when there are no triangles or Jolt rejects them.
	bool CacheMeshShape(
		const std::string& path,
		const std::vector<glm::vec3>& positions,
		const std::vector<uint32_t>& indices
	);

	void SetBodyTransform(flecs::entity_t entity, const PhysicsTransform& transform);

	/// Sync body state from physics backend to ECS
	[[nodiscard]] PhysicsSyncResult GetPhysicsSyncResult(flecs::entity_t entity) const;

	/// Remove body from backend
	void RemoveBody(flecs::entity_t entity);

	/// Check if backend has body
	[[nodiscard]] bool HasBody(flecs::entity_t entity) const;

	/// Apply force and torque to body
	void ApplyForce(flecs::entity_t entity, const glm::vec3& force, const glm::vec3& torque);

	/// Make a dynamic body accelerate by `acceleration` instead of the world gravity: zeroes its Jolt gravity factor and
	/// adds `mass * acceleration * gravity_scale` as a force for the next step (nothing when `use_gravity` is off). Call
	/// it every step; forces don't persist. Wakes the body when `acceleration` changed since the last call. Does nothing
	/// for a missing, kinematic or static body.
	void ApplyBodyGravity(flecs::entity_t entity, const glm::vec3& acceleration);

	/// Return a body `ApplyBodyGravity` took over to the world gravity (its `use_gravity` / `gravity_scale`).
	void ClearBodyGravity(flecs::entity_t entity);

	/// Apply impulse to body
	void ApplyImpulse(flecs::entity_t entity, const glm::vec3& impulse, const glm::vec3& point);

	/// Set linear and angular velocity directly (physics module internal — consume PhysicsVelocityOverride).
	void SetBodyVelocity(flecs::entity_t entity, const glm::vec3& linear, const glm::vec3& angular);

	/// Create a character from a capsule `CollisionShape`. Logs an error naming `entity_name` and creates nothing when
	/// the shape isn't a capsule. `position` is the entity's position (the capsule sits at position + shape offset).
	/// With `CharacterBody::inner_body`, Jolt also adds a kinematic inner body (the same capsule, on the character's
	/// layer, user data = entity) that follows every move, teleport and replayed step.
	void AddCharacter(
		flecs::entity_t entity,
		std::string_view entity_name,
		const glm::vec3& position,
		const CharacterBody& body,
		const CollisionShape& shape
	);

	void RemoveCharacter(flecs::entity_t entity);

	[[nodiscard]] bool HasCharacter(flecs::entity_t entity) const;

	/// Teleport a character to an entity position.
	void SetCharacterPosition(flecs::entity_t entity, const glm::vec3& position);

	/// Set a character's linear velocity. The next step keeps its part along up (unless grounded and not leaving the
	/// ground); `CharacterMove` replaces the planar part, or all of it under zero gravity. ECS code restores a
	/// character for replay through `RestoreCharacter` (character_step.hpp), which also writes the state to its
	/// components.
	void SetCharacterVelocity(flecs::entity_t entity, const glm::vec3& velocity);

	/// Re-detect a character's contacts at its current position, so its ground state matches a position just set.
	/// Uses the step's temp allocator, so never call it while another thread is in the backend (character_step.hpp,
	/// "Where to call them").
	void RefreshCharacterContacts(flecs::entity_t entity);

	/// Advance one character by `delta_time`: planar velocity, gravity along up, grounding, slopes, steps; under zero
	/// gravity, the whole requested velocity instead (free movement), without sticking to the floor. Call before
	/// `StepSimulation` in the same Tick. ECS code steps a character through `StepCharacterTick`
	/// (character_step.hpp), which reads its input and writes the result back.
	void StepCharacter(flecs::entity_t entity, float delta_time, const CharacterStepInput& input);

	/// The character's position and ground state as of the last step.
	[[nodiscard]] CharacterSyncResult GetCharacterSyncResult(flecs::entity_t entity) const;

	/// The entity position last written back to its Transform, for teleport detection.
	[[nodiscard]] glm::vec3 GetCharacterWrittenPosition(flecs::entity_t entity) const;
	void SetCharacterWrittenPosition(flecs::entity_t entity, const glm::vec3& position);

	/// Takes the collision events of every StepSimulation call since the last take, leaving none, so a Frame that ran
	/// several Ticks delivers them all and a Frame that ran none delivers nothing twice. Sorted by (entity_a, entity_b),
	/// stable, so the order doesn't depend on Jolt's thread timing. Safe to call during a step: it takes the same lock
	/// as the job threads that record the events.
	[[nodiscard]] std::vector<CollisionInfo> TakeCollisionEvents();

	/// The closest hit; see `engine::physics::Raycast` (physics_queries.hpp), the public entry point, for the contract.
	[[nodiscard]] std::optional<RaycastResult> Raycast(const Ray& ray, const RaycastFilter& filter = {}) const;

	/// Every hit, one per body, sorted by distance; see `engine::physics::RaycastAll`.
	[[nodiscard]] std::vector<RaycastResult> RaycastAll(const Ray& ray, const RaycastFilter& filter = {}) const;

	/// The first body `shape` (a sphere, capsule or box with sizes > 0) touches, swept along `ray`; see
	/// `engine::physics::SphereCast` for the contract.
	[[nodiscard]] std::optional<RaycastResult>
	CastShape(const ShapeConfig& shape, const Ray& ray, const RaycastFilter& filter = {}) const;

	/// Every entity `shape` (a sphere, capsule or box with sizes > 0) placed at `center`, turned by `rotation`, touches,
	/// sorted by entity id; see `engine::physics::OverlapSphere`.
	[[nodiscard]] std::vector<flecs::entity_t> Overlap(
		const ShapeConfig& shape,
		glm::vec3 center,
		const glm::quat& rotation,
		const RaycastFilter& filter = {}
	) const;

	/// Check if initialized
	[[nodiscard]] bool IsInitialized() const { return initialized_; }

#ifdef ENGINE_PHYSICS_DEBUG_RENDERER
	/// Set the debug renderer that draws the bodies and records each raycast, shape cast and overlap while it's enabled.
	void SetDebugRenderer(JoltDebugRendererAdapter* renderer);

	/// Draw all bodies using the debug renderer
	void DebugDrawBodies() const;
#endif

private:
	// Take a character out of the character-vs-character set, then destroy it. Safe for an unknown entity.
	void DetachCharacter(flecs::entity_t entity);
	void DetachAllCharacters();

	// True while a character or the world steps; a query made then hits nothing (Jolt's state is mid-update).
	[[nodiscard]] bool RejectQueryWhileStepping() const;

	// Hands a cast ray (one MakeJoltRay accepted) and its hits to the debug renderer, if one is installed and enabled.
	void DebugRecordRay(const Ray& ray, std::span<const RaycastResult> hits) const;

	// Hands a shape cast swept from `origin` to `end` (its full length) and its hit to the debug renderer, likewise.
	void DebugRecordShapeCast(
		const ShapeConfig& shape,
		glm::vec3 origin,
		glm::vec3 end,
		const std::optional<RaycastResult>& hit
	) const;

	// Hands an overlap and the bodies it touched (their bounds are outlined) to the debug renderer, likewise.
	void DebugRecordOverlap(
		const ShapeConfig& shape,
		glm::vec3 center,
		const glm::quat& rotation,
		std::span<const JPH::BodyID> touched
	) const;

	PhysicsConfig config_;
	bool initialized_{false};
	mutable bool stepping_{false};

	// Jolt objects
	std::unique_ptr<JPH::TempAllocatorImpl> temp_allocator_;
	std::unique_ptr<JPH::JobSystemThreadPool> job_system_;
	std::unique_ptr<JPH::BroadPhaseLayerInterface> broad_phase_layer_interface_;
	std::unique_ptr<JPH::ObjectVsBroadPhaseLayerFilter> object_vs_broad_phase_layer_filter_;
	std::unique_ptr<JPH::ObjectLayerPairFilter> object_layer_pair_filter_;
	std::unique_ptr<JPH::PhysicsSystem> physics_system_;
	std::unique_ptr<JPH::ContactListener> contact_listener_;
	std::unique_ptr<JPH::CharacterContactListener> character_listener_;
	// The set every character is registered with so characters collide with each other.
	std::unique_ptr<JPH::CharacterVsCharacterCollisionSimple> character_vs_character_;

	// Each rigid body's and character's layer and mask by entity (the Jolt user data), which the contact listeners read to
	// apply the symmetric mask rule. Written outside the step; an entity with no entry collides with everything.
	CollisionFilterTable collision_filters_;

	// Built mesh shapes by resolved path, so entities sharing a model file share one shape. Cleared on Shutdown.
	std::unique_ptr<MeshShapeCache> mesh_shape_cache_;

	// Entity to character mapping; characters are not bodies in the physics system.
	std::unordered_map<flecs::entity_t, std::unique_ptr<CharacterRecord>> characters_;

	// A Jolt body (its BodyID's index and sequence number) and the components it was last built or updated from, so a
	// repeated set is told apart from a change.
	struct BodyRecord {
		uint32_t id{};
		RigidBody body;
		CollisionShape shape;
	};

	// Replaces the record's body with one built from `body` and `shape` at the old body's position and velocity, and
	// points the record at it. False (logged) when the shape can't be built or Jolt refuses; the old body then stays.
	bool RecreateBody(
		flecs::entity_t entity,
		std::string_view entity_name,
		BodyRecord& record,
		const RigidBody& body,
		const CollisionShape& shape
	);

	// Entity to Jolt body mapping
	std::unordered_map<flecs::entity_t, BodyRecord> entity_to_body_;
	/// Bodies running on their own `Gravity`, with the acceleration last applied.
	std::unordered_map<flecs::entity_t, glm::vec3> body_gravity_;

#ifdef ENGINE_PHYSICS_DEBUG_RENDERER
	JoltDebugRendererAdapter* debug_renderer_ = nullptr;
#endif
};

} // namespace engine::physics
