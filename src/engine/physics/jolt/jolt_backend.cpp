#include "jolt_backend.hpp"

#include <algorithm>
#include <cstdarg>
#include <mutex>
#include <ranges>
#include <span>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>

#include <spdlog/spdlog.h>

// Jolt Physics includes. Order matters!
// clang-format off
#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/CylinderShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Body/BodyLock.h>
// clang-format on

#include "jolt_debug_renderer.hpp"

namespace engine::physics {

// A Jolt character plus what the backend needs to place it. Not a body: the physics system never sees it.
struct CharacterRecord {
	JPH::Ref<JPH::CharacterVirtual> character;
	CharacterBody settings;
	glm::vec3 shape_offset{0.0F}; // capsule center relative to the entity origin, in the up-aligned frame
	glm::vec3 written_position{0.0F};
};

struct MeshShapeCache {
	std::unordered_map<std::string, JPH::ShapeRefC> shapes;
};

// Jolt callbacks
static void JoltTraceImpl(const char* fmt, ...) {
	va_list args;
	va_start(args, fmt);
	char buffer[1024];
	vsnprintf(buffer, sizeof(buffer), fmt, args);
	va_end(args);
	spdlog::trace("[Jolt] {}", buffer);
}

#ifdef JPH_ENABLE_ASSERTS
static bool JoltAssertFailedImpl(const char* expr, const char* msg, const char* file, uint32_t line) {
	spdlog::error("[Jolt] Assert: {} at {}:{}: {}", expr, file, line, msg ? msg : "");
	return true;
}
#endif

namespace {
// Jolt's allocator hooks, Factory, type registration and default material are process-global, shared by every backend
// (one per physics world). They're set up once, by the first Initialize, and torn down at process exit, never when a
// world shuts down, so worlds come and go in any order and a later world reuses the registration. That's the usage
// Jolt expects (register once per process), and registering again after UnregisterTypes crashes on WASM.
class JoltGlobals {
public:
	JoltGlobals() {
		JPH::RegisterDefaultAllocator();
		JPH::Trace = JoltTraceImpl;
#ifdef JPH_ENABLE_ASSERTS
		JPH::AssertFailed = JoltAssertFailedImpl;
#endif
		JPH::Factory::sInstance = new JPH::Factory();
		JPH::RegisterTypes();
	}

	// Runs during static destruction. Jolt's own statics that RegisterTypes creates finish constructing before this
	// object does, so they're destroyed after it. On WASM the page closes without running it.
	~JoltGlobals() {
		JPH::UnregisterTypes();
		delete JPH::Factory::sInstance;
		JPH::Factory::sInstance = nullptr;
	}

	JoltGlobals(const JoltGlobals&) = delete;
	JoltGlobals& operator=(const JoltGlobals&) = delete;
	JoltGlobals(JoltGlobals&&) = delete;
	JoltGlobals& operator=(JoltGlobals&&) = delete;
};

// Sets up the Jolt globals on the first call; later calls do nothing. A function-local static rather than a world
// singleton because it outlives every world.
void EnsureJoltGlobals() { static const JoltGlobals globals; }
} // namespace

// Layer configuration. A Jolt ObjectLayer encodes (CollisionLayer, moving bit) as layer * 2 + moving, so each
// CollisionLayer has a non-moving and a moving object layer on the two broad-phase layers. Contacts look only at the
// moving bit (non-moving never meets non-moving); queries filter on the CollisionLayer.
namespace {
// A query ray shorter than this has no direction and hits nothing.
constexpr float kMinRayDirectionLength = 1e-6F;

constexpr JPH::BroadPhaseLayer BP_LAYER_NON_MOVING(0);
constexpr JPH::BroadPhaseLayer BP_LAYER_MOVING(1);

// The layer a body goes on: `layer`, or Default (with an error) for an index outside 0 to kMaxCollisionLayers - 1,
// which a script or the REST API can write. The registry caps game layers below that, so level JSON can't.
CollisionLayer ValidLayer(const CollisionLayer layer) {
	if (static_cast<uint32_t>(layer) < kMaxCollisionLayers) return layer;
	spdlog::error(
		"[Physics] Collision layer {} is out of range (0 to {}); the body goes on Default",
		static_cast<int>(layer),
		kMaxCollisionLayers - 1
	);
	return CollisionLayer::Default;
}

// Encodes (layer, moving) as layer * 2 + moving: 64 object layers for the 32 collision layers, well within Jolt's
// 16-bit ObjectLayer.
JPH::ObjectLayer ToObjectLayer(const CollisionLayer layer, const bool moving) {
	return static_cast<JPH::ObjectLayer>(static_cast<uint32_t>(ValidLayer(layer)) * 2U + (moving ? 1U : 0U));
}
constexpr bool IsMoving(const JPH::ObjectLayer layer) { return (layer & 1U) != 0U; }
constexpr uint32_t CollisionLayerIndex(const JPH::ObjectLayer layer) { return static_cast<uint32_t>(layer) >> 1U; }

class BroadPhaseLayerInterfaceImpl : public JPH::BroadPhaseLayerInterface {
public:
	[[nodiscard]] uint32_t GetNumBroadPhaseLayers() const override { return 2; }

	[[nodiscard]] JPH::BroadPhaseLayer GetBroadPhaseLayer(const JPH::ObjectLayer layer) const override {
		return IsMoving(layer) ? BP_LAYER_MOVING : BP_LAYER_NON_MOVING;
	}

#ifdef JPH_EXTERNAL_PROFILE
	[[nodiscard]] const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer layer) const override {
		return static_cast<JPH::BroadPhaseLayer::Type>(layer) == 0 ? "NON_MOVING" : "MOVING";
	}
#endif
};

class ObjectVsBroadPhaseLayerFilterImpl : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
	[[nodiscard]] bool ShouldCollide(const JPH::ObjectLayer layer, const JPH::BroadPhaseLayer bp_layer) const override {
		// Non-moving only collides with moving.
		return IsMoving(layer) || bp_layer == BP_LAYER_MOVING;
	}
};

class ObjectLayerPairFilterImpl : public JPH::ObjectLayerPairFilter {
public:
	[[nodiscard]] bool ShouldCollide(const JPH::ObjectLayer layer1, const JPH::ObjectLayer layer2) const override {
		return IsMoving(layer1) || IsMoving(layer2);
	}
};

// Query filters for RaycastFilter: a layer mask on the CollisionLayer, and entities to pass through.
class LayerMaskFilter final : public JPH::ObjectLayerFilter {
public:
	explicit LayerMaskFilter(const uint32_t mask) : mask_(mask) {}
	[[nodiscard]] bool ShouldCollide(const JPH::ObjectLayer layer) const override {
		return ((mask_ >> CollisionLayerIndex(layer)) & 1U) != 0U;
	}

private:
	uint32_t mask_;
};

class IgnoreEntitiesFilter final : public JPH::BodyFilter {
public:
	explicit IgnoreEntitiesFilter(const std::span<const flecs::entity_t> ignore) : ignore_(ignore) {}
	[[nodiscard]] bool ShouldCollideLocked(const JPH::Body& body) const override {
		return std::ranges::find(ignore_, body.GetUserData()) == ignore_.end();
	}

private:
	std::span<const flecs::entity_t> ignore_;
};

// Sets a flag for a scope, so queries made while the world steps can refuse.
class ScopedFlag {
public:
	explicit ScopedFlag(bool& flag) : flag_(flag) { flag_ = true; }
	~ScopedFlag() { flag_ = false; }
	ScopedFlag(const ScopedFlag&) = delete;
	ScopedFlag& operator=(const ScopedFlag&) = delete;
	ScopedFlag(ScopedFlag&&) = delete;
	ScopedFlag& operator=(ScopedFlag&&) = delete;

private:
	bool& flag_;
};

// The symmetric mask rule: two entities collide only when each one's mask includes the other's layer. An entity with no
// entry (or whose entry is the default, every layer) takes part in every contact.
bool MasksAllowContact(const CollisionFilterTable& filters, const flecs::entity_t a, const flecs::entity_t b) {
	const auto filter_a = filters.find(a);
	const auto filter_b = filters.find(b);
	if (filter_a == filters.end() || filter_b == filters.end()) return true;
	return (filter_a->second.mask & filter_b->second.layer_bit) != 0U
		   && (filter_b->second.mask & filter_a->second.layer_bit) != 0U;
}

// Jolt calls the contact callbacks from its job threads, several at once when bodies start touching in the same step,
// so every access to `events_` holds `events_mutex_`.
class ContactListenerImpl : public JPH::ContactListener {
public:
	explicit ContactListenerImpl(const CollisionFilterTable& filters) : filters_(filters) {}

	/// Hands over the events since the last call, sorted by (entity_a, entity_b) so the order doesn't depend on thread
	/// timing. The sort is stable, so one pair's events keep the order of the steps that produced them. Safe from any
	/// thread, during a step or not.
	[[nodiscard]] std::vector<CollisionInfo> TakeEvents() {
		std::vector<CollisionInfo> events;
		{
			const std::scoped_lock lock(events_mutex_);
			events = std::exchange(events_, {});
		}
		std::ranges::stable_sort(events, {}, [](const CollisionInfo& e) { return std::pair(e.entity_a, e.entity_b); });
		return events;
	}

	JPH::ValidateResult OnContactValidate(
		const JPH::Body& body1,
		const JPH::Body& body2,
		JPH::RVec3Arg,
		const JPH::CollideShapeResult&
	) override {
		return MasksAllowContact(filters_, body1.GetUserData(), body2.GetUserData())
				   ? JPH::ValidateResult::AcceptAllContactsForThisBodyPair
				   : JPH::ValidateResult::RejectAllContactsForThisBodyPair;
	}

	void OnContactAdded(
		const JPH::Body& body1,
		const JPH::Body& body2,
		const JPH::ContactManifold& manifold,
		JPH::ContactSettings&
	) override {
		CollisionInfo info;
		info.entity_a = body1.GetUserData();
		info.entity_b = body2.GetUserData();

		for (uint32_t i = 0; i < manifold.mRelativeContactPointsOn1.size(); ++i) {
			ContactPoint point;
			JPH::Vec3 world_pt = manifold.GetWorldSpaceContactPointOn1(i);
			point.position = {world_pt.GetX(), world_pt.GetY(), world_pt.GetZ()};
			point.normal = {
				manifold.mWorldSpaceNormal.GetX(),
				manifold.mWorldSpaceNormal.GetY(),
				manifold.mWorldSpaceNormal.GetZ()
			};
			point.penetration_depth = manifold.mPenetrationDepth;
			info.contacts.push_back(point);
		}
		const std::scoped_lock lock(events_mutex_);
		events_.push_back(std::move(info));
	}

private:
	const CollisionFilterTable& filters_;
	std::mutex events_mutex_;
	std::vector<CollisionInfo> events_;
};

// A character's contacts with bodies and with other characters follow the same mask rule. Both the character and the
// thing it hits carry their entity as Jolt user data.
class CharacterListenerImpl final : public JPH::CharacterContactListener {
public:
	explicit CharacterListenerImpl(const CollisionFilterTable& filters) : filters_(filters) {}

	bool OnContactValidate(const JPH::CharacterVirtual* character, const JPH::CharacterContact& contact) override {
		return MasksAllowContact(filters_, character->GetUserData(), contact.mUserData);
	}
	bool
	OnCharacterContactValidate(const JPH::CharacterVirtual* character, const JPH::CharacterContact& contact) override {
		return MasksAllowContact(filters_, character->GetUserData(), contact.mUserData);
	}

	// Another character's velocity doesn't carry this one: a character walking into a standing one stops, it doesn't
	// shove it along (pushing is up to the game).
	void OnCharacterContactAdded(
		const JPH::CharacterVirtual*,
		const JPH::CharacterContact&,
		JPH::CharacterContactSettings& settings
	) override {
		settings.mCanPushCharacter = false;
	}
	void OnCharacterContactPersisted(
		const JPH::CharacterVirtual*,
		const JPH::CharacterContact&,
		JPH::CharacterContactSettings& settings
	) override {
		settings.mCanPushCharacter = false;
	}

private:
	const CollisionFilterTable& filters_;
};
} // namespace

JoltBackend::JoltBackend(const PhysicsConfig& config) :
		config_(config), mesh_shape_cache_(std::make_unique<MeshShapeCache>()) {}

JoltBackend::~JoltBackend() { Shutdown(); }

bool JoltBackend::Initialize() {
	if (initialized_) {
		spdlog::warn("[Physics] Already initialized");
		return true;
	}

	EnsureJoltGlobals();

	temp_allocator_ = std::make_unique<JPH::TempAllocatorImpl>(10 * 1024 * 1024);

	// Jolt's job threads work only inside PhysicsSystem::Update (StepSimulation); the rest of the backend is called
	// from the main thread only, and takes no lock except around the collision events. See the README, "Threading".

	auto num_threads = std::max(1U, std::thread::hardware_concurrency() - 1);
	job_system_ = std::make_unique<JPH::JobSystemThreadPool>(
		JPH::cMaxPhysicsJobs,
		JPH::cMaxPhysicsBarriers,
		static_cast<int>(num_threads)
	);

	broad_phase_layer_interface_ = std::make_unique<BroadPhaseLayerInterfaceImpl>();
	object_vs_broad_phase_layer_filter_ = std::make_unique<ObjectVsBroadPhaseLayerFilterImpl>();
	object_layer_pair_filter_ = std::make_unique<ObjectLayerPairFilterImpl>();

	physics_system_ = std::make_unique<JPH::PhysicsSystem>();
	physics_system_->Init(
		65536,
		0,
		65536,
		10240,
		*broad_phase_layer_interface_,
		*object_vs_broad_phase_layer_filter_,
		*object_layer_pair_filter_
	);

	physics_system_->SetGravity({config_.gravity.x, config_.gravity.y, config_.gravity.z});

	contact_listener_ = std::make_unique<ContactListenerImpl>(collision_filters_);
	physics_system_->SetContactListener(contact_listener_.get());
	character_listener_ = std::make_unique<CharacterListenerImpl>(collision_filters_);
	character_vs_character_ = std::make_unique<JPH::CharacterVsCharacterCollisionSimple>();

	spdlog::info("[Physics] Jolt initialized with {} threads", num_threads);
	initialized_ = true;
	return true;
}

void JoltBackend::Shutdown() {
	if (!initialized_) return;

	auto& body_interface = physics_system_->GetBodyInterface();
	for (const auto& record : entity_to_body_ | std::views::values) {
		JPH::BodyID bid(record.id);
		body_interface.RemoveBody(bid);
		body_interface.DestroyBody(bid);
	}
	entity_to_body_.clear();
	DetachAllCharacters();
	characters_.clear();
	collision_filters_.clear();
	mesh_shape_cache_->shapes.clear();

	physics_system_.reset();
	contact_listener_.reset();
	character_listener_.reset();
	character_vs_character_.reset();
	object_layer_pair_filter_.reset();
	object_vs_broad_phase_layer_filter_.reset();
	broad_phase_layer_interface_.reset();
	job_system_.reset();
	temp_allocator_.reset();

	spdlog::info("[Physics] Jolt shutdown");
	initialized_ = false;
}

void JoltBackend::SetGravity(const glm::vec3& gravity) const {
	if (physics_system_) {
		physics_system_->SetGravity({gravity.x, gravity.y, gravity.z});
	}
}

glm::vec3 JoltBackend::GetGravity() const {
	if (physics_system_) {
		const auto g = physics_system_->GetGravity();
		return {g.GetX(), g.GetY(), g.GetZ()};
	}
	return config_.gravity;
}

void JoltBackend::StepSimulation(const float delta_time) const {
	if (!initialized_ || !physics_system_) return;

	const ScopedFlag stepping(stepping_);
	physics_system_->Update(delta_time, config_.collision_steps, temp_allocator_.get(), job_system_.get());
}

static JPH::EMotionType ToJoltMotionType(const MotionType type) {
	switch (type) {
	case MotionType::Static: return JPH::EMotionType::Static;
	case MotionType::Kinematic: return JPH::EMotionType::Kinematic;
	case MotionType::Dynamic: return JPH::EMotionType::Dynamic;
	}
	return JPH::EMotionType::Dynamic;
}

static JPH::ShapeRefC CreateShape(const ShapeConfig& cfg) {
	switch (cfg.type) {
	case ShapeType::Box:
	{
		JPH::BoxShapeSettings settings({cfg.box_half_extents.x, cfg.box_half_extents.y, cfg.box_half_extents.z});
		return settings.Create().Get();
	}
	case ShapeType::Sphere:
	{
		JPH::SphereShapeSettings settings(cfg.sphere_radius);
		return settings.Create().Get();
	}
	case ShapeType::Capsule:
	{
		JPH::CapsuleShapeSettings settings(cfg.capsule_height * 0.5F, cfg.capsule_radius);
		return settings.Create().Get();
	}
	case ShapeType::Cylinder:
	{
		JPH::CylinderShapeSettings settings(cfg.cylinder_height * 0.5F, cfg.cylinder_radius);
		return settings.Create().Get();
	}
	case ShapeType::ConvexHull:
	{
		if (!cfg.vertices.empty()) {
			std::vector<JPH::Vec3> verts;
			for (const auto& v : cfg.vertices) {
				verts.emplace_back(v.x, v.y, v.z);
			}
			JPH::ConvexHullShapeSettings settings(verts.data(), static_cast<int>(verts.size()));
			return settings.Create().Get();
		}
		return nullptr; // no vertices: the caller logs; never a silent box
	}
	case ShapeType::Mesh:
	{
		if (cfg.vertices.empty() || cfg.indices.empty()) return nullptr;
		JPH::TriangleList triangles;
		for (size_t i = 0; i + 2 < cfg.indices.size(); i += 3) {
			const auto& v0 = cfg.vertices[cfg.indices[i]];
			const auto& v1 = cfg.vertices[cfg.indices[i + 1]];
			const auto& v2 = cfg.vertices[cfg.indices[i + 2]];
			triangles.push_back(
				JPH::Triangle(
					JPH::Float3(v0.x, v0.y, v0.z),
					JPH::Float3(v1.x, v1.y, v1.z),
					JPH::Float3(v2.x, v2.y, v2.z)
				)
			);
		}
		JPH::MeshShapeSettings settings(triangles);
		return settings.Create().Get();
	}
	case ShapeType::Compound:
	{
		JPH::StaticCompoundShapeSettings settings;
		for (const auto& child_data : cfg.compound_children) {
			// Create a ShapeConfig from the ChildShape to reuse CreateShape
			ShapeConfig child_cfg;
			child_cfg.type = child_data.type;
			child_cfg.box_half_extents = child_data.box_half_extents;
			child_cfg.sphere_radius = child_data.sphere_radius;
			child_cfg.capsule_radius = child_data.capsule_radius;
			child_cfg.capsule_height = child_data.capsule_height;
			child_cfg.cylinder_radius = child_data.cylinder_radius;
			child_cfg.cylinder_height = child_data.cylinder_height;

			if (auto child = CreateShape(child_cfg)) {
				settings.AddShape(
					{child_data.position.x, child_data.position.y, child_data.position.z},
					{child_data.rotation.x, child_data.rotation.y, child_data.rotation.z, child_data.rotation.w},
					child
				);
			}
		}
		return settings.Create().Get();
	}
	default: break;
	}

	// Default box
	JPH::BoxShapeSettings settings({0.5F, 0.5F, 0.5F});
	return settings.Create().Get();
}

static ShapeConfig MakeShapeConfig(const CollisionShape& shape) {
	ShapeConfig cfg;
	cfg.type = shape.type;
	cfg.box_half_extents = shape.box_half_extents;
	cfg.sphere_radius = shape.sphere_radius;
	cfg.capsule_radius = shape.capsule_radius;
	cfg.capsule_height = shape.capsule_height;
	cfg.cylinder_radius = shape.cylinder_radius;
	cfg.cylinder_height = shape.cylinder_height;
	cfg.offset = shape.offset;
	cfg.rotation = shape.rotation;
	cfg.compound_children = shape.compound_children;
	return cfg;
}

// The static mesh shape CacheMeshShape built for a model file, unplaced (see PlaceShape). Logs one error and returns
// null when the body can't be a mesh: not static, or no shape cached for the file (unreadable, or no triangles).
static JPH::ShapeRefC BuildMeshShape(
	MeshShapeCache& cache,
	const std::string_view entity_name,
	const RigidBody& body,
	const CollisionShape& shape
) {
	if (body.motion_type != MotionType::Static) {
		spdlog::error(
			"[Physics] Entity '{}': a mesh collider needs a static rigid_body (path '{}').",
			entity_name,
			shape.mesh_path
		);
		return nullptr;
	}

	const auto cached = cache.shapes.find(shape.mesh_path);
	if (cached == cache.shapes.end()) {
		spdlog::error(
			"[Physics] Entity '{}': mesh collider '{}' is missing, unreadable, or has no triangles.",
			entity_name,
			shape.mesh_path
		);
		return nullptr;
	}
	return cached->second;
}

// Places a rigid body's shape at its authored offset and rotation from the entity origin, so the body's position stays
// the entity's. Characters apply their own offset instead (CharacterRecord::shape_offset).
static JPH::ShapeRefC PlaceShape(const JPH::ShapeRefC& shape_ref, const CollisionShape& shape) {
	const bool identity_rotation = shape.rotation == glm::quat{1.0F, 0.0F, 0.0F, 0.0F};
	if (shape.offset == glm::vec3{0.0F} && identity_rotation) return shape_ref;
	return JPH::RotatedTranslatedShapeSettings(
			   JPH::Vec3(shape.offset.x, shape.offset.y, shape.offset.z),
			   JPH::Quat(shape.rotation.x, shape.rotation.y, shape.rotation.z, shape.rotation.w),
			   shape_ref
	)
		.Create()
		.Get();
}

// Builds a rigid body's placed Jolt shape, or logs an error naming the entity and returns null.
static JPH::ShapeRefC BuildBodyShape(
	MeshShapeCache& cache,
	const std::string_view entity_name,
	const RigidBody& body,
	const CollisionShape& shape
) {
	JPH::ShapeRefC jolt_shape;
	if (shape.type == ShapeType::Mesh) {
		jolt_shape = BuildMeshShape(cache, entity_name, body, shape);
		if (!jolt_shape) return nullptr;
	}
	else if (shape.type == ShapeType::ConvexHull) {
		spdlog::error("[Physics] Entity '{}': a convex hull collider has no vertices to build from.", entity_name);
		return nullptr;
	}
	else {
		jolt_shape = CreateShape(MakeShapeConfig(shape));
		if (!jolt_shape) {
			spdlog::error("[Physics] Entity '{}': failed to create shape.", entity_name);
			return nullptr;
		}
	}
	return PlaceShape(jolt_shape, shape);
}

// Reads a body's position, rotation and velocities.
static PhysicsSyncResult ReadBodyState(const JPH::BodyInterface& body_interface, const JPH::BodyID bid) {
	JPH::RVec3 pos;
	JPH::Quat rot{};
	body_interface.GetPositionAndRotation(bid, pos, rot);
	const JPH::Vec3 lin_vel = body_interface.GetLinearVelocity(bid);
	const JPH::Vec3 ang_vel = body_interface.GetAngularVelocity(bid);
	return {
		.position = {pos.GetX(), pos.GetY(), pos.GetZ()},
		.rotation = {rot.GetW(), rot.GetX(), rot.GetY(), rot.GetZ()},
		.linear_velocity = {lin_vel.GetX(), lin_vel.GetY(), lin_vel.GetZ()},
		.angular_velocity = {ang_vel.GetX(), ang_vel.GetY(), ang_vel.GetZ()},
	};
}

// Whether the body has motion properties, which Jolt needs to make it kinematic or dynamic. A body created static has
// none; one created kinematic or dynamic keeps them after being made static.
static bool HasMotionProperties(const JPH::BodyLockInterface& locks, const JPH::BodyID bid) {
	const JPH::BodyLockRead lock(locks, bid);
	return lock.Succeeded() && lock.GetBody().GetMotionPropertiesUnchecked() != nullptr;
}

// The one RigidBody -> Jolt mapping, for a new body and a changed one alike: everything but the shape and the user data.
// A body without motion properties stays static whatever `body.motion_type` asks, and skips the fields that live in
// them (gravity, CCD, damping, mass).
static void ApplyRigidBody(
	JPH::BodyInterface& body_interface,
	const JPH::BodyLockInterface& locks,
	const JPH::BodyID bid,
	const RigidBody& body
) {
	const bool has_motion = HasMotionProperties(locks, bid);
	const MotionType motion_type = has_motion ? body.motion_type : MotionType::Static;

	body_interface.SetMotionType(bid, ToJoltMotionType(motion_type), JPH::EActivation::Activate);
	// The moving bit of the object layer follows the motion type.
	body_interface.SetObjectLayer(bid, ToObjectLayer(body.layer, motion_type != MotionType::Static));
	body_interface.SetFriction(bid, body.friction);
	body_interface.SetRestitution(bid, body.restitution);
	if (motion_type == MotionType::Static) return;

	body_interface.SetGravityFactor(bid, body.use_gravity ? body.gravity_scale : 0.0F);
	body_interface.SetMotionQuality(
		bid,
		body.enable_ccd ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete
	);

	const JPH::BodyLockWrite lock(locks, bid);
	if (!lock.Succeeded()) return;
	JPH::Body& jolt_body = lock.GetBody();
	JPH::MotionProperties* motion = jolt_body.GetMotionProperties();
	motion->SetLinearDamping(body.linear_damping);
	motion->SetAngularDamping(body.angular_damping);
	if (motion_type == MotionType::Dynamic) {
		// The shape's inertia, scaled to the authored mass (Jolt's EOverrideMassProperties::CalculateInertia).
		JPH::MassProperties mass_properties = jolt_body.GetShape()->GetMassProperties();
		mass_properties.ScaleToMass(body.mass);
		motion->SetMassProperties(JPH::EAllowedDOFs::All, mass_properties);
	}
}

// Creates and adds a body at `transform`, then applies `body` to it; an invalid BodyID (logged) when Jolt refuses.
static JPH::BodyID CreateJoltBody(
	JPH::BodyInterface& body_interface,
	const JPH::BodyLockInterface& locks,
	const flecs::entity_t entity,
	const JPH::ShapeRefC& jolt_shape,
	const PhysicsTransform& transform,
	const RigidBody& body
) {
	JPH::BodyCreationSettings settings(
		jolt_shape,
		{transform.position.x, transform.position.y, transform.position.z},
		{transform.rotation.x, transform.rotation.y, transform.rotation.z, transform.rotation.w},
		ToJoltMotionType(body.motion_type),
		ToObjectLayer(body.layer, body.motion_type != MotionType::Static)
	);
	settings.mAllowSleeping = true;
	settings.mUserData = entity;

	const JPH::BodyID bid = body_interface.CreateAndAddBody(settings, JPH::EActivation::Activate);
	if (bid.IsInvalid()) {
		spdlog::error("[Physics] Failed to create body for entity {}", entity);
		return bid;
	}
	ApplyRigidBody(body_interface, locks, bid, body);
	return bid;
}

bool JoltBackend::HasMeshShape(const std::string& path) const { return mesh_shape_cache_->shapes.contains(path); }

bool JoltBackend::CacheMeshShape(
	const std::string& path,
	const std::vector<glm::vec3>& positions,
	const std::vector<uint32_t>& indices
) {
	if (indices.empty()) return false;
	ShapeConfig cfg;
	cfg.type = ShapeType::Mesh;
	cfg.vertices = positions;
	cfg.indices = indices;
	JPH::ShapeRefC mesh = CreateShape(cfg);
	if (!mesh) {
		spdlog::error("[Physics] Jolt rejected the mesh collider '{}'.", path);
		return false;
	}
	mesh_shape_cache_->shapes.emplace(path, std::move(mesh));
	return true;
}

void JoltBackend::SyncBodyToBackend(
	const flecs::entity_t entity,
	const std::string_view entity_name,
	const PhysicsTransform& transform,
	const RigidBody& body,
	const CollisionShape& shape
) {
	if (!initialized_) {
		spdlog::error("[Physics] Cannot sync - not initialized");
		return;
	}

	collision_filters_[entity] = {.layer_bit = LayerBit(ValidLayer(body.layer)), .mask = body.collision_mask};

	auto& body_interface = physics_system_->GetBodyInterface();
	const auto& locks = physics_system_->GetBodyLockInterface();
	const auto existing = entity_to_body_.find(entity);

	if (existing == entity_to_body_.end()) {
		const JPH::ShapeRefC jolt_shape = BuildBodyShape(*mesh_shape_cache_, entity_name, body, shape);
		if (!jolt_shape) return;
		if (const JPH::BodyID bid = CreateJoltBody(body_interface, locks, entity, jolt_shape, transform, body);
			!bid.IsInvalid()) {
			entity_to_body_[entity] = {.id = bid.GetIndexAndSequenceNumber(), .body = body, .shape = shape};
		}
		return;
	}

	BodyRecord& record = existing->second;
	if (record.body == body && record.shape == shape) return;

	const JPH::BodyID bid(record.id);
	// Jolt can't make a body without motion properties (one created static) kinematic or dynamic, so that takes a new body.
	const bool leaves_static = record.body.motion_type != body.motion_type
							   && body.motion_type != MotionType::Static
							   && !HasMotionProperties(locks, bid);
	const bool recreate = record.shape != shape || leaves_static;

	if (!recreate || !RecreateBody(entity, entity_name, record, body, shape)) {
		// In place; also after a failed recreate (logged), so the rest of the change still reaches the old body.
		ApplyRigidBody(body_interface, locks, bid, body);
	}
	// Recorded even when a recreate failed, so setting the same values again doesn't retry and log the failure again.
	record.body = body;
	record.shape = shape;
}

bool JoltBackend::RecreateBody(
	const flecs::entity_t entity,
	const std::string_view entity_name,
	BodyRecord& record,
	const RigidBody& body,
	const CollisionShape& shape
) {
	const JPH::ShapeRefC jolt_shape = BuildBodyShape(*mesh_shape_cache_, entity_name, body, shape);
	if (!jolt_shape) return false;

	auto& body_interface = physics_system_->GetBodyInterface();
	const JPH::BodyID old_bid(record.id);
	const PhysicsSyncResult state = ReadBodyState(body_interface, old_bid);
	const JPH::BodyID new_bid = CreateJoltBody(
		body_interface,
		physics_system_->GetBodyLockInterface(),
		entity,
		jolt_shape,
		{.position = state.position, .rotation = state.rotation},
		body
	);
	if (new_bid.IsInvalid()) return false;

	body_interface.RemoveBody(old_bid);
	body_interface.DestroyBody(old_bid);
	if (body.motion_type != MotionType::Static) {
		body_interface.SetLinearAndAngularVelocity(
			new_bid,
			{state.linear_velocity.x, state.linear_velocity.y, state.linear_velocity.z},
			{state.angular_velocity.x, state.angular_velocity.y, state.angular_velocity.z}
		);
	}
	record.id = new_bid.GetIndexAndSequenceNumber();
	return true;
}

void JoltBackend::SetBodyTransform(const flecs::entity_t entity, const PhysicsTransform& transform) {
	auto& body_interface = physics_system_->GetBodyInterface();

	if (const auto it = entity_to_body_.find(entity); it != entity_to_body_.end()) {
		const JPH::BodyID bid(it->second.id);
		const JPH::Vec3 linear_vel = body_interface.GetLinearVelocity(bid);
		const JPH::Vec3 angular_vel = body_interface.GetAngularVelocity(bid);
		body_interface.SetPositionAndRotationWhenChanged(
			bid,
			{transform.position.x, transform.position.y, transform.position.z},
			{transform.rotation.x, transform.rotation.y, transform.rotation.z, transform.rotation.w},
			JPH::EActivation::Activate
		);
		body_interface.SetLinearVelocity(bid, linear_vel);
		body_interface.SetAngularVelocity(bid, angular_vel);
		body_interface.ActivateBody(bid);
	}
}

PhysicsSyncResult JoltBackend::GetPhysicsSyncResult(const flecs::entity_t entity) const {
	if (const auto it = entity_to_body_.find(entity); it != entity_to_body_.end()) {
		return ReadBodyState(physics_system_->GetBodyInterface(), JPH::BodyID(it->second.id));
	}
	return {};
}

void JoltBackend::RemoveBody(const flecs::entity_t entity) {
	if (const auto it = entity_to_body_.find(entity); it != entity_to_body_.end()) {
		auto& body_interface = physics_system_->GetBodyInterface();
		const JPH::BodyID bid(it->second.id);
		if (!bid.IsInvalid() && body_interface.IsAdded(bid)) {
			body_interface.RemoveBody(bid);
		}
		if (!bid.IsInvalid()) {
			body_interface.DestroyBody(bid);
		}
		entity_to_body_.erase(it);
		collision_filters_.erase(entity);
		body_gravity_.erase(entity);
	}
}

bool JoltBackend::HasBody(const flecs::entity_t entity) const { return entity_to_body_.contains(entity); }

void JoltBackend::ApplyForce(const flecs::entity_t entity, const glm::vec3& force, const glm::vec3& torque) {
	if (const auto it = entity_to_body_.find(entity); it != entity_to_body_.end()) {
		auto& body_interface = physics_system_->GetBodyInterface();
		const JPH::BodyID bid(it->second.id);
		if (glm::length(force) > 0.0F) {
			body_interface.AddForce(bid, {force.x, force.y, force.z});
		}
		if (glm::length(torque) > 0.0F) {
			body_interface.AddTorque(bid, {torque.x, torque.y, torque.z});
		}
	}
}

void JoltBackend::ApplyBodyGravity(const flecs::entity_t entity, const glm::vec3& acceleration) {
	const auto it = entity_to_body_.find(entity);
	if (it == entity_to_body_.end() || it->second.body.motion_type != MotionType::Dynamic) return;
	const RigidBody& body = it->second.body;
	auto& body_interface = physics_system_->GetBodyInterface();
	const JPH::BodyID bid(it->second.id);

	// Re-zeroed every step: a RigidBody change in between reapplies the factor.
	body_interface.SetGravityFactor(bid, 0.0F);
	const auto [applied, inserted] = body_gravity_.try_emplace(entity, acceleration);
	const bool changed = inserted || applied->second != acceleration;
	applied->second = acceleration;
	if (changed) body_interface.ActivateBody(bid);
	if (!body.use_gravity) return;

	const glm::vec3 force = acceleration * (body.mass * body.gravity_scale);
	body_interface.AddForce(bid, {force.x, force.y, force.z}, JPH::EActivation::DontActivate);
}

void JoltBackend::ClearBodyGravity(const flecs::entity_t entity) {
	if (body_gravity_.erase(entity) == 0) return;
	const auto it = entity_to_body_.find(entity);
	if (it == entity_to_body_.end() || it->second.body.motion_type != MotionType::Dynamic) return;
	const RigidBody& body = it->second.body;
	auto& body_interface = physics_system_->GetBodyInterface();
	const JPH::BodyID bid(it->second.id);
	body_interface.SetGravityFactor(bid, body.use_gravity ? body.gravity_scale : 0.0F);
	body_interface.ActivateBody(bid);
}

void JoltBackend::ApplyImpulse(const flecs::entity_t entity, const glm::vec3& impulse, const glm::vec3& point) {
	if (const auto it = entity_to_body_.find(entity); it != entity_to_body_.end()) {
		auto& body_interface = physics_system_->GetBodyInterface();
		const JPH::BodyID bid(it->second.id);
		const JPH::Vec3 jolt_impulse{impulse.x, impulse.y, impulse.z};
		if (glm::length(point) > 0.0F) {
			body_interface.AddImpulse(bid, jolt_impulse, JPH::RVec3(point.x, point.y, point.z));
		}
		else {
			body_interface.AddImpulse(bid, jolt_impulse);
		}
	}
}

void JoltBackend::SetBodyVelocity(const flecs::entity_t entity, const glm::vec3& linear, const glm::vec3& angular) {
	if (const auto it = entity_to_body_.find(entity); it != entity_to_body_.end()) {
		auto& body_interface = physics_system_->GetBodyInterface();
		const JPH::BodyID bid(it->second.id);
		body_interface.SetLinearAndAngularVelocity(
			bid,
			{linear.x, linear.y, linear.z},
			{angular.x, angular.y, angular.z}
		);
	}
}

namespace {
constexpr float kMinGravityLength = 1e-6F;
// A grounded character whose vertical speed is below this isn't moving away from the ground.
constexpr float kLeavingGroundSpeed = 0.1F;

JPH::Vec3 ToJolt(const glm::vec3& v) { return {v.x, v.y, v.z}; }
glm::vec3 FromJolt(const JPH::Vec3 v) { return {v.GetX(), v.GetY(), v.GetZ()}; }

// up = -normalize(gravity); zero gravity keeps world Y so a character in zero-g still has an up to stand on.
JPH::Vec3 UpFromGravity(const glm::vec3& gravity) {
	const float length = glm::length(gravity);
	return length < kMinGravityLength ? JPH::Vec3::sAxisY() : ToJolt(-gravity / length);
}

// Rotates the capsule's Y axis onto up.
JPH::Quat AlignToUp(const JPH::Vec3 up) { return JPH::Quat::sFromTo(JPH::Vec3::sAxisY(), up); }

// A character always moves, so its inner body (and the filters for its own collision checks) use the moving layer.
JPH::ObjectLayer CharacterObjectLayer(const CharacterBody& body) { return ToObjectLayer(body.layer, true); }
} // namespace

void JoltBackend::AddCharacter(
	const flecs::entity_t entity,
	const std::string_view entity_name,
	const glm::vec3& position,
	const CharacterBody& body,
	const CollisionShape& shape
) {
	if (!initialized_) return;
	if (shape.type != ShapeType::Capsule) {
		spdlog::error("[Physics] Entity '{}': a character_body needs a capsule collision_shape.", entity_name);
		return;
	}
	DetachCharacter(entity);

	const JPH::ShapeRefC capsule = CreateShape(MakeShapeConfig(shape));
	if (!capsule) {
		spdlog::error("[Physics] Entity '{}': failed to create the character capsule.", entity_name);
		return;
	}

	const JPH::Vec3 up = JPH::Vec3::sAxisY();
	JPH::CharacterVirtualSettings settings;
	settings.mShape = capsule;
	settings.mUp = up;
	settings.mMaxSlopeAngle = glm::radians(body.max_slope_deg);
	settings.mMass = body.mass;
	settings.mMaxStrength = body.push_strength;
	// Only contacts below the capsule's bottom hemisphere count as support (Jolt's character sample does the same).
	settings.mSupportingVolume = JPH::Plane(up, -shape.capsule_radius);
	if (body.inner_body) {
		// Jolt places the inner body at the character's position (the capsule center) with its rotation, so the same
		// unplaced capsule lines up with the character's own, and gives it the character's user data (the entity).
		settings.mInnerBodyShape = capsule;
		settings.mInnerBodyLayer = CharacterObjectLayer(body);
	}

	auto record = std::make_unique<CharacterRecord>();
	record->settings = body;
	record->shape_offset = shape.offset;
	record->written_position = position;
	record->character = new JPH::CharacterVirtual(
		&settings,
		ToJolt(position + shape.offset),
		JPH::Quat::sIdentity(),
		entity,
		physics_system_.get()
	);
	record->character->SetListener(character_listener_.get());
	// Characters see each other through this set, as well as through any inner body. Removed before the character dies.
	record->character->SetCharacterVsCharacterCollision(character_vs_character_.get());
	character_vs_character_->Add(record->character);
	collision_filters_[entity] = {.layer_bit = LayerBit(ValidLayer(body.layer)), .mask = body.collision_mask};
	characters_[entity] = std::move(record);
}

void JoltBackend::DetachCharacter(const flecs::entity_t entity) {
	const auto it = characters_.find(entity);
	if (it == characters_.end()) return;
	character_vs_character_->Remove(it->second->character);
	it->second->character->SetCharacterVsCharacterCollision(nullptr);
	characters_.erase(it);
}

void JoltBackend::DetachAllCharacters() {
	for (const auto& record : characters_ | std::views::values) {
		character_vs_character_->Remove(record->character);
		record->character->SetCharacterVsCharacterCollision(nullptr);
	}
}

void JoltBackend::RemoveCharacter(const flecs::entity_t entity) {
	DetachCharacter(entity);
	collision_filters_.erase(entity);
}

bool JoltBackend::HasCharacter(const flecs::entity_t entity) const { return characters_.contains(entity); }

void JoltBackend::SetCharacterPosition(const flecs::entity_t entity, const glm::vec3& position) {
	const auto it = characters_.find(entity);
	if (it == characters_.end()) return;
	CharacterRecord& record = *it->second;
	const JPH::Quat align = record.character->GetRotation();
	record.character->SetPosition(ToJolt(position) + align * ToJolt(record.shape_offset));
	record.written_position = position;
}

void JoltBackend::SetCharacterVelocity(const flecs::entity_t entity, const glm::vec3& velocity) {
	if (const auto it = characters_.find(entity); it != characters_.end()) {
		it->second->character->SetLinearVelocity(ToJolt(velocity));
	}
}

void JoltBackend::RefreshCharacterContacts(const flecs::entity_t entity) {
	const auto it = characters_.find(entity);
	if (it == characters_.end()) return;
	const JPH::ObjectLayer layer = CharacterObjectLayer(it->second->settings);
	it->second->character->RefreshContacts(
		physics_system_->GetDefaultBroadPhaseLayerFilter(layer),
		physics_system_->GetDefaultLayerFilter(layer),
		{},
		{},
		*temp_allocator_
	);
}

void JoltBackend::StepCharacter(const flecs::entity_t entity, const float delta_time, const CharacterStepInput& input) {
	const auto it = characters_.find(entity);
	if (it == characters_.end()) return;
	CharacterRecord& record = *it->second;
	JPH::CharacterVirtual& character = *record.character;

	const JPH::Vec3 up = UpFromGravity(input.gravity);
	const JPH::Vec3 old_up = character.GetUp();
	const JPH::Quat old_rotation = character.GetRotation();
	const JPH::Quat align = AlignToUp(up);
	if (!up.IsClose(old_up)) {
		// The capsule's center moves with the entity origin when up changes, so keep the origin fixed.
		const JPH::RVec3 origin = character.GetPosition() - old_rotation * ToJolt(record.shape_offset);
		character.SetUp(up);
		character.SetRotation(align);
		character.SetPosition(origin + align * ToJolt(record.shape_offset));
	}

	const JPH::Vec3 move = ToJolt(input.move_velocity);
	const JPH::Vec3 gravity = ToJolt(input.gravity);
	// Free movement: with no gravity there's no floor to walk on, so the move is the whole velocity, every axis of it.
	const bool free_move = glm::length(input.gravity) < kMinGravityLength;
	if (free_move) {
		character.SetLinearVelocity(move);
	}
	else {
		const JPH::Vec3 planar = move - up * move.Dot(up);
		const float vertical_speed = character.GetLinearVelocity().Dot(up);
		const bool on_ground = character.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
		float kept_vertical = (on_ground && vertical_speed < kLeavingGroundSpeed) ? 0.0F : vertical_speed;
		if (on_ground && input.jump_speed > 0.0F) {
			kept_vertical = input.jump_speed;
		}
		character.SetLinearVelocity(planar + up * kept_vertical + gravity * delta_time);
	}

	// The strength caps the impulse a contact gives a body, so zero makes bodies obstacles. A replayed step must not
	// move bodies (it can't undo it), so it runs at zero and the configured strength comes back after.
	character.SetMaxStrength(input.push_bodies ? record.settings.push_strength : 0.0F);

	JPH::CharacterVirtual::ExtendedUpdateSettings update_settings;
	// Sticking to the floor would pull a freely moving character back down as it lifts off.
	update_settings.mStickToFloorStepDown = free_move ? JPH::Vec3::sZero() : -up * record.settings.stick_to_floor;
	update_settings.mWalkStairsStepUp = up * record.settings.step_height;
	const JPH::ObjectLayer layer = CharacterObjectLayer(record.settings);
	const ScopedFlag stepping(stepping_);
	character.ExtendedUpdate(
		delta_time,
		gravity,
		update_settings,
		physics_system_->GetDefaultBroadPhaseLayerFilter(layer),
		physics_system_->GetDefaultLayerFilter(layer),
		{},
		{},
		*temp_allocator_
	);
}

CharacterSyncResult JoltBackend::GetCharacterSyncResult(const flecs::entity_t entity) const {
	CharacterSyncResult result;
	const auto it = characters_.find(entity);
	if (it == characters_.end()) return result;
	const CharacterRecord& record = *it->second;
	const JPH::CharacterVirtual& character = *record.character;

	const JPH::Vec3 center = JPH::Vec3(character.GetPosition());
	result.position = FromJolt(center - character.GetRotation() * ToJolt(record.shape_offset));
	result.velocity = FromJolt(character.GetLinearVelocity());
	result.grounded = character.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround;
	if (result.grounded) {
		result.ground_normal = FromJolt(character.GetGroundNormal());
		if (const auto* ground = physics_system_->GetBodyLockInterface().TryGetBody(character.GetGroundBodyID())) {
			result.ground_entity = ground->GetUserData();
		}
	}
	else {
		result.ground_normal = FromJolt(character.GetUp());
	}
	return result;
}

glm::vec3 JoltBackend::GetCharacterWrittenPosition(const flecs::entity_t entity) const {
	const auto it = characters_.find(entity);
	return it == characters_.end() ? glm::vec3{0.0F} : it->second->written_position;
}

void JoltBackend::SetCharacterWrittenPosition(const flecs::entity_t entity, const glm::vec3& position) {
	if (const auto it = characters_.find(entity); it != characters_.end()) {
		it->second->written_position = position;
	}
}

std::vector<CollisionInfo> JoltBackend::TakeCollisionEvents() {
	if (contact_listener_) {
		return dynamic_cast<ContactListenerImpl*>(contact_listener_.get())->TakeEvents();
	}
	return {};
}

bool JoltBackend::RejectQueryWhileStepping() const {
	if (!stepping_) return false;
	spdlog::error(
		"[Physics] A physics query was made while the physics world steps; it hits nothing. Query outside PhysicsStep."
	);
	return true;
}

namespace {
// The Jolt ray for a query: a normalized direction scaled by max_distance, so a hit's fraction times max_distance is
// its distance. Empty for a ray that can hit nothing.
std::optional<JPH::RRayCast> MakeJoltRay(const Ray& ray) {
	const float length = glm::length(ray.direction);
	if (length < kMinRayDirectionLength || ray.max_distance <= 0.0F) return std::nullopt;
	return JPH::RRayCast(ToJolt(ray.origin), ToJolt(ray.direction / length * ray.max_distance));
}

// Fills a hit from Jolt's result. Inside a convex shape (fraction 0) there is no surface at the hit point, so the
// normal faces back along the ray.
RaycastResult MakeRaycastResult(
	const JPH::PhysicsSystem& system,
	const JPH::RRayCast& jolt_ray,
	const JPH::RayCastResult& hit,
	const float max_distance
) {
	RaycastResult result;
	const JPH::RVec3 point = jolt_ray.GetPointOnRay(hit.mFraction);
	result.hit_point = FromJolt(JPH::Vec3(point));
	result.distance = hit.mFraction * max_distance;
	result.normal = FromJolt(-jolt_ray.mDirection.Normalized());
	const JPH::BodyLockRead lock(system.GetBodyLockInterface(), hit.mBodyID);
	if (!lock.Succeeded()) return result;
	const JPH::Body& body = lock.GetBody();
	result.entity = body.GetUserData();
	if (hit.mFraction > 0.0F) {
		result.normal = FromJolt(body.GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, point));
	}
	return result;
}
} // namespace

std::optional<RaycastResult> JoltBackend::Raycast(const Ray& ray, const RaycastFilter& filter) const {
	if (!physics_system_ || RejectQueryWhileStepping()) return std::nullopt;
	const auto jolt_ray = MakeJoltRay(ray);
	if (!jolt_ray) return std::nullopt;

	const LayerMaskFilter layer_filter(filter.layer_mask);
	const IgnoreEntitiesFilter body_filter(filter.ignore);
	JPH::RayCastResult hit;
	std::optional<RaycastResult> result;
	if (physics_system_->GetNarrowPhaseQuery().CastRay(*jolt_ray, hit, {}, layer_filter, body_filter)) {
		result = MakeRaycastResult(*physics_system_, *jolt_ray, hit, ray.max_distance);
	}
	DebugRecordRay(ray, result ? std::span<const RaycastResult>(&*result, 1) : std::span<const RaycastResult>{});
	return result;
}

std::vector<RaycastResult> JoltBackend::RaycastAll(const Ray& ray, const RaycastFilter& filter) const {
	if (!physics_system_ || RejectQueryWhileStepping()) return {};
	const auto jolt_ray = MakeJoltRay(ray);
	if (!jolt_ray) return {};

	// Jolt reports a hit per sub-shape (each triangle of a mesh, each child of a compound); keep each body's nearest.
	const LayerMaskFilter layer_filter(filter.layer_mask);
	const IgnoreEntitiesFilter body_filter(filter.ignore);
	JPH::AllHitCollisionCollector<JPH::CastRayCollector> collector;
	physics_system_->GetNarrowPhaseQuery().CastRay(*jolt_ray, {}, collector, {}, layer_filter, body_filter);
	collector.Sort();

	std::vector<RaycastResult> results;
	std::vector<JPH::BodyID> seen;
	for (const JPH::RayCastResult& hit : collector.mHits) {
		if (std::ranges::find(seen, hit.mBodyID) != seen.end()) continue;
		seen.push_back(hit.mBodyID);
		results.push_back(MakeRaycastResult(*physics_system_, *jolt_ray, hit, ray.max_distance));
	}
	DebugRecordRay(ray, results);
	return results;
}

namespace {
// The Jolt shape for a shape cast or overlap: a sphere, an upright capsule or a box. A box's convex radius shrinks to
// fit a thin box (Jolt refuses one thinner than its radius). Null for any other type.
JPH::ShapeRefC MakeQueryShape(const ShapeConfig& cfg) {
	switch (cfg.type) {
	case ShapeType::Sphere: return new JPH::SphereShape(cfg.sphere_radius);
	case ShapeType::Capsule: return new JPH::CapsuleShape(cfg.capsule_height * 0.5F, cfg.capsule_radius);
	case ShapeType::Box:
	{
		const glm::vec3& half = cfg.box_half_extents;
		const float convex_radius = std::min({JPH::cDefaultConvexRadius, half.x, half.y, half.z});
		return new JPH::BoxShape(ToJolt(half), convex_radius);
	}
	default: return nullptr;
	}
}

flecs::entity_t BodyEntity(const JPH::PhysicsSystem& system, const JPH::BodyID id) {
	return system.GetBodyInterface().GetUserData(id);
}
} // namespace

std::optional<RaycastResult>
JoltBackend::CastShape(const ShapeConfig& shape, const Ray& ray, const RaycastFilter& filter) const {
	if (!physics_system_ || RejectQueryWhileStepping()) return std::nullopt;
	const float length = glm::length(ray.direction);
	if (length < kMinRayDirectionLength || ray.max_distance <= 0.0F) return std::nullopt;
	const JPH::ShapeRefC query_shape = MakeQueryShape(shape);
	if (query_shape == nullptr) return std::nullopt;

	const glm::vec3 direction = ray.direction / length;
	const JPH::RShapeCast cast(
		query_shape,
		JPH::Vec3::sOne(),
		JPH::RMat44::sTranslation(ToJolt(ray.origin)),
		ToJolt(direction * ray.max_distance)
	);
	JPH::ShapeCastSettings settings;
	// Report a cast that starts touching a body (fraction 0), as a ray starting inside a shape does, with the deepest
	// point so the normal says which way is out.
	settings.mBackFaceModeConvex = JPH::EBackFaceMode::CollideWithBackFaces;
	settings.mReturnDeepestPoint = true;

	const LayerMaskFilter layer_filter(filter.layer_mask);
	const IgnoreEntitiesFilter body_filter(filter.ignore);
	JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
	physics_system_->GetNarrowPhaseQuery()
		.CastShape(cast, settings, JPH::RVec3::sZero(), collector, {}, layer_filter, body_filter);

	std::optional<RaycastResult> result;
	if (collector.HadHit()) {
		// The penetration axis points from the cast shape into the body, so the body's surface normal is its opposite.
		const JPH::ShapeCastResult& hit = collector.mHit;
		const bool has_axis = hit.mPenetrationAxis.LengthSq() > kMinRayDirectionLength * kMinRayDirectionLength;
		result = RaycastResult{
			.entity = BodyEntity(*physics_system_, hit.mBodyID2),
			.hit_point = FromJolt(hit.mContactPointOn2),
			.normal = has_axis ? FromJolt(-hit.mPenetrationAxis.Normalized()) : -direction,
			.distance = hit.mFraction * ray.max_distance
		};
	}
	DebugRecordShapeCast(shape, ray.origin, ray.origin + direction * ray.max_distance, result);
	return result;
}

std::vector<flecs::entity_t> JoltBackend::Overlap(
	const ShapeConfig& shape,
	const glm::vec3 center,
	const glm::quat& rotation,
	const RaycastFilter& filter
) const {
	if (!physics_system_ || RejectQueryWhileStepping()) return {};
	const JPH::ShapeRefC query_shape = MakeQueryShape(shape);
	if (query_shape == nullptr) return {};

	const JPH::RMat44 transform = JPH::RMat44::sRotationTranslation(
		JPH::Quat(rotation.x, rotation.y, rotation.z, rotation.w).Normalized(),
		ToJolt(center)
	);
	JPH::CollideShapeSettings settings;
	// A shape inside a closed mesh, or behind one of its triangles, still touches it.
	settings.mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;

	const LayerMaskFilter layer_filter(filter.layer_mask);
	const IgnoreEntitiesFilter body_filter(filter.ignore);
	JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
	physics_system_->GetNarrowPhaseQuery().CollideShape(
		query_shape,
		JPH::Vec3::sOne(),
		transform,
		settings,
		JPH::RVec3::sZero(),
		collector,
		{},
		layer_filter,
		body_filter
	);

	// Jolt reports a hit per sub-shape (each triangle of a mesh, each child of a compound); keep one per body.
	std::vector<JPH::BodyID> bodies;
	bodies.reserve(collector.mHits.size());
	for (const JPH::CollideShapeResult& hit : collector.mHits) {
		bodies.push_back(hit.mBodyID2);
	}
	std::ranges::sort(bodies, {}, &JPH::BodyID::GetIndexAndSequenceNumber);
	const auto duplicate_bodies = std::ranges::unique(bodies);
	bodies.erase(duplicate_bodies.begin(), duplicate_bodies.end());
	DebugRecordOverlap(shape, center, rotation, bodies);

	// Bodies are unique, but the entities they map to aren't promised to be, so they get their own pass.
	std::vector<flecs::entity_t> entities;
	entities.reserve(bodies.size());
	for (const JPH::BodyID body : bodies) {
		entities.push_back(BodyEntity(*physics_system_, body));
	}
	std::ranges::sort(entities);
	const auto duplicates = std::ranges::unique(entities);
	entities.erase(duplicates.begin(), duplicates.end());
	return entities;
}

void JoltBackend::DebugRecordRay(
	[[maybe_unused]] const Ray& ray,
	[[maybe_unused]] const std::span<const RaycastResult> hits
) const {
#ifdef ENGINE_PHYSICS_DEBUG_RENDERER
	if (debug_renderer_ == nullptr || !debug_renderer_->Enabled()) return;
	const float length = glm::length(ray.direction);
	debug_renderer_->RecordRay(ray.origin, ray.origin + ray.direction / length * ray.max_distance, hits);
#endif
}

void JoltBackend::DebugRecordShapeCast(
	[[maybe_unused]] const ShapeConfig& shape,
	[[maybe_unused]] const glm::vec3 origin,
	[[maybe_unused]] const glm::vec3 end,
	[[maybe_unused]] const std::optional<RaycastResult>& hit
) const {
#ifdef ENGINE_PHYSICS_DEBUG_RENDERER
	if (debug_renderer_ == nullptr || !debug_renderer_->Enabled()) return;
	debug_renderer_->RecordShapeCast(shape, origin, end, hit);
#endif
}

void JoltBackend::DebugRecordOverlap(
	[[maybe_unused]] const ShapeConfig& shape,
	[[maybe_unused]] const glm::vec3 center,
	[[maybe_unused]] const glm::quat& rotation,
	[[maybe_unused]] const std::span<const JPH::BodyID> touched
) const {
#ifdef ENGINE_PHYSICS_DEBUG_RENDERER
	if (debug_renderer_ == nullptr || !debug_renderer_->Enabled()) return;
	std::vector<DebugBounds> bounds;
	bounds.reserve(touched.size());
	const JPH::BodyInterface& bodies = physics_system_->GetBodyInterface();
	for (const JPH::BodyID body : touched) {
		const JPH::AABox box = bodies.GetTransformedShape(body).GetWorldSpaceBounds();
		bounds.push_back({.min = FromJolt(JPH::Vec3(box.mMin)), .max = FromJolt(JPH::Vec3(box.mMax))});
	}
	// Drawn as queried: Jolt is handed the rotation normalized, and glm scales by a non-unit one.
	debug_renderer_->RecordOverlap(shape, center, glm::normalize(rotation), bounds);
#endif
}

#ifdef ENGINE_PHYSICS_DEBUG_RENDERER
void JoltBackend::SetDebugRenderer(JoltDebugRendererAdapter* renderer) { debug_renderer_ = renderer; }

void JoltBackend::DebugDrawBodies() const {
	if (!physics_system_ || !debug_renderer_) return;

	// Draw all bodies using Jolt's debug drawing system
	physics_system_->DrawBodies(JPH::BodyManager::DrawSettings{}, debug_renderer_);
}
#endif

} // namespace engine::physics
