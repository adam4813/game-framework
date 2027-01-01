#include "jolt_module.hpp"

#include <memory>
#include <string>

#include <flecs.h>

#include "../physics_components.hpp"
#include "character_step.hpp"
#include "engine/assets/assets.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/input/input.hpp"
#include "engine/render/render.hpp"
#include "engine/spatial/spatial.hpp"
#include "jolt_backend.hpp"
#include "jolt_debug_renderer.hpp"

namespace engine::physics::jolt {

namespace {
// Name for log messages: the entity's name, or its id when unnamed.
std::string EntityLabel(const flecs::entity& e) { return e.name() ? std::string{e.name()} : std::to_string(e.id()); }

// Creates the entity's character once it has both CharacterBody and a CollisionShape. Called from the observers
// for either component, since level JSON applies components alphabetically.
void CreateCharacter(JoltBackend& sys, const flecs::entity e) {
	if (sys.HasCharacter(e.id())) return;
	const auto* body = e.try_get<CharacterBody>();
	const auto* shape = e.try_get<CollisionShape>();
	if (!body || !shape) return;
	if (e.has<RigidBody>()) {
		ecs::Log(e.world()).error(
			"[Physics] Entity '{}': a character_body can't also be a rigid_body.",
			EntityLabel(e)
		);
		return;
	}
	const auto* local = e.try_get<spatial::Transform>();
	sys.AddCharacter(e.id(), EntityLabel(e), local ? local->position : glm::vec3{0.0F}, *body, *shape);
}

// Builds the mesh collider for the model file at `path` from its mesh Asset, the one import its drawing and bounds read
// too. Called from observers, whose entity is on a stage: a mesh Asset this first load made there would not be readable
// until the merge, so it is loaded on the real world, which an observer may write.
void CacheMeshShape(JoltBackend& sys, const flecs::entity e, const std::string& path) {
	const flecs::world world{const_cast<flecs::world_t*>(ecs_get_world(e.world().c_ptr()))};
	const flecs::entity mesh = assets::LoadMesh(world, path);
	if (const auto* data = mesh ? mesh.try_get<assets::MeshAsset>() : nullptr) {
		sys.CacheMeshShape(path, data->positions, data->indices);
	}
}

// Creates the entity's body, or brings it up to date with `rb` and `cs` (SyncBodyToBackend says what changes in place
// and what recreates). Called from the observers for either component, since level JSON applies them alphabetically.
void SyncRigidBody(JoltBackend& sys, const flecs::entity e, const RigidBody& rb, const CollisionShape& cs) {
	const auto* wt = e.try_get<const spatial::WorldTransform>();
	// A body created before its transform starts at the identity; PhysicsSetBodyTransform moves it.
	const PhysicsTransform phys_transform = wt ? PhysicsTransform::FromMatrix(wt->matrix) : PhysicsTransform{};
	if (cs.type == ShapeType::Mesh && !cs.mesh_path.empty() && !sys.HasMeshShape(cs.mesh_path)) {
		CacheMeshShape(sys, e, cs.mesh_path);
	}
	sys.SyncBodyToBackend(e.id(), EntityLabel(e), phys_transform, rb, cs);

	if (rb.motion_type == MotionType::Dynamic && !e.has<PhysicsVelocity>()) {
		e.set<PhysicsVelocity>({});
	}
}

#ifdef ENGINE_PHYSICS_DEBUG_RENDERER
// Creates the debug renderer (off until the debug render key toggles it) and its systems. Constructing the adapter
// makes it Jolt's global DebugRenderer::sInstance. The adapter lives as long as the world (its singleton), so the
// systems hold a plain pointer.
void InstallDebugRenderer(const flecs::world& world, JoltBackend& physics) {
	const auto debug_renderer = std::make_shared<JoltDebugRendererAdapter>();
	physics.SetDebugRenderer(debug_renderer.get());
	world.component<std::shared_ptr<JoltDebugRendererAdapter>>();
	world.set<std::shared_ptr<JoltDebugRendererAdapter>>(debug_renderer);
	JoltDebugRendererAdapter* adapter = debug_renderer.get();

	// === SYSTEM: Queue the physics debug lines ===
	// Body wireframes and recorded raycasts go onto the LineQueue as depth-tested lines. PreStore: once per Frame and
	// single-threaded, before ExtractLines moves the queue into the RenderFrame in OnStore. Not scoped to GameScene: it
	// must also drain the rays a menu scene casts while debug drawing is on.
	std::ignore = world.system<const JoltBackend>("PhysicsDebugRender")
					  .kind(flecs::PreStore)
					  .term_at<JoltBackend>()
					  .src<JoltBackend>()
					  .each([adapter](flecs::iter& it, size_t, const JoltBackend& sys) {
						  if (!adapter->Enabled()) return;
						  sys.DebugDrawBodies();
						  adapter->Flush(it.stage().get_mut<render::LineQueue>().lines);
					  });

	// === SYSTEM: Toggle debug rendering on the "debug_draw" Action ===
	// The InputState term keeps it out of a world with no input.
	world.component<input::InputState>();
	std::ignore = world.system<const input::InputState>("PhysicsDebugRenderSync")
					  .kind(flecs::OnUpdate)
					  .term_at<input::InputState>()
					  .src<input::InputState>()
					  .each([adapter](const flecs::iter& it, size_t, const input::InputState&) {
						  if (input::GetAction(it.stage(), input::kDebugDrawAction).pressed) {
							  adapter->SetEnabled(!adapter->Enabled());
						  }
					  })
					  .add<ecs::GameScene>();
}
#endif

} // namespace

JoltModule::JoltModule(const flecs::world& world) {
	ecs::RegisterPipelineTags(world); // a bare world has none
	// Initialize Jolt backend
	world.component<JoltBackend>();
	world.emplace<JoltBackend>(world.get<PhysicsConfig>());
	auto& physics = world.get_mut<JoltBackend>();
	if (!physics.Initialize()) {
		ecs::Log(world).error("[JoltModule] Failed to initialize Jolt");
		return;
	}

	// The simulation systems below are FixedStep: each runs once per Tick, in phase order, with the fixed dt (see
	// engine/fixed_step/README.md). Pause stops the whole fixed step, so they don't carry Pausable.
	//
	// Threading: every system and observer in this module runs on the main thread. None is .multi_threaded(), and
	// none may become one: JoltBackend's bookkeeping takes no lock. Jolt's own job threads run only inside
	// PhysicsSystem::Update (PhysicsStep), where they call the contact listeners, which lock what they share. See the
	// physics README, "Threading".

	// === SYSTEM: Apply forces each Tick ===
	// Runs once per entity that has PhysicsForce
	std::ignore = world.system<const PhysicsForce, JoltBackend>("PhysicsApplyForces")
					  .kind(flecs::OnUpdate)
					  .term_at<JoltBackend>()
					  .src<JoltBackend>()
					  .each([](const flecs::entity& e, const PhysicsForce& force, JoltBackend& sys) {
						  if (sys.HasBody(e.id())) {
							  sys.ApplyForce(e.id(), force.force, force.torque);
						  }
						  if (force.clear_after_apply) {
							  if (!e.remove<PhysicsForce>()) {
								  ecs::Log(e.world()).warn(
									  "[PhysicsApplyForces] Failed to remove PhysicsForce from entity {}",
									  e.id()
								  );
							  }
						  }
					  })
					  .add<ecs::FixedStep>()
					  .add<ecs::GameScene>();

	// === SYSTEM: Apply impulses each Tick ===
	// Impulses are single-use and removed after application
	std::ignore = world.system<const PhysicsImpulse, JoltBackend>("PhysicsApplyImpulses")
					  .kind(flecs::OnValidate)
					  .term_at<JoltBackend>()
					  .src<JoltBackend>()
					  .each([](const flecs::entity& e, const PhysicsImpulse& impulse, JoltBackend& sys) {
						  if (sys.HasBody(e.id())) {
							  sys.ApplyImpulse(e.id(), impulse.impulse, impulse.point);
						  }
						  if (!e.remove<PhysicsImpulse>()) {
							  ecs::Log(e.world()).warn(
								  "[PhysicsApplyImpulses] Failed to remove PhysicsImpulse from entity {}",
								  e.id()
							  );
						  }
					  })
					  .add<ecs::FixedStep>()
					  .add<ecs::GameScene>();

	// === SYSTEM: Apply velocity overrides each Tick ===
	// Single-use: sets the body's velocity directly and removes the component. Used for state
	// restore (e.g. loading a save snapshot) where you need to land at an exact velocity rather
	// than accumulate forces/impulses.
	std::ignore = world.system<const PhysicsVelocityOverride, JoltBackend>("PhysicsApplyVelocityOverrides")
					  .kind(flecs::OnUpdate)
					  .term_at<JoltBackend>()
					  .src<JoltBackend>()
					  .each([](const flecs::entity& e, const PhysicsVelocityOverride& vov, JoltBackend& sys) {
						  if (sys.HasBody(e.id())) {
							  sys.SetBodyVelocity(e.id(), vov.linear, vov.angular);
						  }
						  e.remove<PhysicsVelocityOverride>();
					  })
					  .add<ecs::FixedStep>()
					  .add<ecs::GameScene>();

	// === Characters ===
	// A Transform position that differs from the one last written back is a teleport; rotation is ignored, so a game
	// can drive facing every frame. Runs before PhysicsStep so the move starts from the teleported spot.
	std::ignore = world.system<const spatial::Transform>("CharacterTeleport")
					  .with<CharacterBody>()
					  .kind(flecs::OnUpdate)
					  .each([](const flecs::iter& it, const size_t i, const spatial::Transform& local) {
						  auto& sys = it.stage().get_mut<JoltBackend>();
						  const flecs::entity_t id = it.entity(i).id();
						  if (sys.HasCharacter(id) && local.position != sys.GetCharacterWrittenPosition(id)) {
							  sys.SetCharacterPosition(id, local.position);
						  }
					  })
					  .add<ecs::FixedStep>()
					  .add<ecs::GameScene>();

	// Reacts to OnSet (not OnAdd) so the observer reads the authored values, and tolerates either component arriving
	// first.
	std::ignore = world.observer<const CharacterBody, JoltBackend>("CharacterAdd")
					  .event(flecs::OnSet)
					  .term_at<JoltBackend>()
					  .src<JoltBackend>()
					  .run([](flecs::iter& it) {
						  auto& sys = it.stage().get_mut<JoltBackend>();
						  while (it.next()) {
							  for (const size_t i : it) {
								  CreateCharacter(sys, it.entity(i));
							  }
						  }
					  });
	std::ignore = world.observer<const CollisionShape, JoltBackend>("CharacterAddOnCollisionShape")
					  .event(flecs::OnSet)
					  .with<CharacterBody>()
					  .filter()
					  .term_at<JoltBackend>()
					  .src<JoltBackend>()
					  .run([](flecs::iter& it) {
						  auto& sys = it.stage().get_mut<JoltBackend>();
						  while (it.next()) {
							  for (const size_t i : it) {
								  CreateCharacter(sys, it.entity(i));
							  }
						  }
					  });
	// A rigid_body arriving after the character_body (JSON order) makes the pairing invalid.
	std::ignore = world.observer<const RigidBody, JoltBackend>("CharacterRejectRigidBody")
					  .event(flecs::OnSet)
					  .with<CharacterBody>()
					  .filter()
					  .term_at<JoltBackend>()
					  .src<JoltBackend>()
					  .each([](const flecs::entity e, const RigidBody&, JoltBackend& sys) {
						  if (!sys.HasCharacter(e.id())) return;
						  ecs::Log(e.world()).error(
							  "[Physics] Entity '{}': a character_body can't also be a rigid_body.",
							  EntityLabel(e)
						  );
						  sys.RemoveCharacter(e.id());
					  });
	std::ignore =
		world.observer<const CharacterBody, JoltBackend>("CharacterRemove")
			.event(flecs::OnRemove)
			.term_at<JoltBackend>()
			.src<JoltBackend>()
			.each([](const flecs::entity& e, const CharacterBody&, JoltBackend& sys) { sys.RemoveCharacter(e.id()); });
	std::ignore =
		world.observer<const CollisionShape, JoltBackend>("CharacterRemoveOnCollisionShape")
			.event(flecs::OnRemove)
			.with<CharacterBody>()
			.filter()
			.term_at<JoltBackend>()
			.src<JoltBackend>()
			.each([](const flecs::entity& e, const CollisionShape&, JoltBackend& sys) { sys.RemoveCharacter(e.id()); });

	// A body with Gravity falls by it instead of the world gravity, and Gravity removed puts it back.
	std::ignore =
		world.observer<const Gravity, JoltBackend>("BodyGravityRemove")
			.event(flecs::OnRemove)
			.with<RigidBody>()
			.filter()
			.term_at<JoltBackend>()
			.src<JoltBackend>()
			.each([](const flecs::entity e, const Gravity&, JoltBackend& sys) { sys.ClearBodyGravity(e.id()); });
	auto body_gravity = world.query_builder<const Gravity>().with<RigidBody>().build();

	auto characters = world.query_builder<CharacterMove*, const Gravity*>().with<CharacterBody>().build();

	// === SYSTEM: Step physics simulation ===
	// Steps the characters and then the world exactly once per Tick, by the fixed dt. The characters step on this (the
	// main) thread; StepSimulation hands the world step to Jolt's job threads and returns once they finish.
	// It steps through its own queries, which the pipeline can't see, so the read<>() terms below declare what they
	// read. They match nothing; they make the pipeline merge before this step when an earlier system of the Tick
	// declares a write<>() of one of these, so a component added or removed then reaches this Tick's step.
	std::ignore = world.system<const JoltBackend, const PhysicsWorldConfig>("PhysicsStep")
					  .kind(flecs::OnUpdate)
					  .term_at<JoltBackend>()
					  .src<JoltBackend>()
					  .term_at<PhysicsWorldConfig>()
					  .src<PhysicsWorldConfig>()
					  .read<CharacterBody>()
					  .read<CharacterMove>()
					  .read<Gravity>()
					  .read<RigidBody>()
					  .run([characters, body_gravity](flecs::iter& it) {
						  auto& sys = it.stage().get_mut<JoltBackend>();
						  const auto& cfg = it.stage().get<PhysicsWorldConfig>();
						  const float dt = it.delta_time();

						  sys.SetGravity(cfg.gravity);

						  // Characters move first so the simulation step sees their new positions.
						  // StepCharacterTick steps a single character the same way.
						  characters.each([&](const flecs::entity e, CharacterMove* move, const Gravity* gravity) {
							  sys.StepCharacter(e.id(), dt, MakeCharacterStepInput(move, gravity, cfg.gravity));
							  ConsumeJumpRequest(move);
						  });
						  body_gravity.each([&](const flecs::entity e, const Gravity& gravity) {
							  sys.ApplyBodyGravity(e.id(), gravity.acceleration);
						  });
						  sys.StepSimulation(dt);

						  // Spin through the iterator to ensure ECS systems are aware of the iteration
						  while (it.next());
					  })
					  .add<ecs::FixedStep>()
					  .add<ecs::GameScene>();

	// === OBSERVER: Create, update or recreate the physics body when RigidBody is set ===
	// Reacts to OnSet, not OnAdd: on the real world (a scene's own level load) `set<RigidBody>` adds the
	// component default-constructed and fires OnAdd before copying the value in, so an OnAdd observer would see
	// MotionType::Dynamic and build the wrong body. A set after the body exists updates it (in place where Jolt
	// allows, else by recreating it); a set with the values already applied does nothing, so repeated sets during a
	// scene load are free.
	// CollisionShape MUST already be present — RigidBody without CollisionShape is an authoring
	// error and will NOT create a body. If CollisionShape arrives after RigidBody (e.g. component
	// order in a level file), PhysicsSyncBodyOnCollisionShape below handles that case.
	std::ignore = world.observer<const RigidBody, JoltBackend>("PhysicsSyncBody")
					  .event(flecs::OnSet)
					  .term_at<JoltBackend>()
					  .src<JoltBackend>()
					  .each([](const flecs::entity e, const RigidBody& rb, JoltBackend& sys) {
						  const auto* cs = e.try_get<CollisionShape>();
						  if (!cs) {
							  ecs::Log(e.world()).warn(
								  "[Physics] Entity '{}' has RigidBody but no CollisionShape — body creation "
								  "deferred until CollisionShape is added.",
								  EntityLabel(e)
							  );
							  return;
						  }
						  SyncRigidBody(sys, e, rb, *cs);
					  });

	// === OBSERVER: Create or rebuild the physics body when CollisionShape is set on an entity with RigidBody ===
	// Covers CollisionShape authored after RigidBody (JSON component order), and a shape changed after creation, which
	// recreates the body.
	std::ignore = world.observer<const CollisionShape, JoltBackend>("PhysicsSyncBodyOnCollisionShape")
					  .event(flecs::OnSet)
					  .with<RigidBody>()
					  .filter()
					  .term_at<JoltBackend>()
					  .src<JoltBackend>()
					  .each([](const flecs::entity e, const CollisionShape& cs, JoltBackend& sys) {
						  SyncRigidBody(sys, e, e.get<RigidBody>(), cs);
					  });

	// === OBSERVER: Remove bodies from backend on RigidBody removal ===
	std::ignore = world.observer<const RigidBody, JoltBackend>("PhysicsRemoveBody")
					  .event(flecs::OnRemove)
					  .term_at<JoltBackend>()
					  .src<JoltBackend>()
					  .each([](const flecs::entity& e, const RigidBody&, JoltBackend& sys) { sys.RemoveBody(e.id()); });

	// Moves the body whenever its WorldTransform is set: the Transform seed (TransformSeedWorldTransform)
	// after a level load or spawn, or a teleport. Covers a body created before its transform arrived
	// (JSON component order puts rigid_body before transform), which starts at the identity. OnSet,
	// not OnAdd: an undeferred set fires OnAdd with the default value, which would pin it to the origin.
	// RigidBody is a filter term so a RigidBody set doesn't trigger it: a plain with<RigidBody>() would, moving the body
	// back to a WorldTransform that may be stale (a kinematic body without PhysicsVelocity isn't written back).
	std::ignore = world.observer<const spatial::WorldTransform, JoltBackend>("PhysicsSetBodyTransform")
					  .event(flecs::OnSet)
					  .with<RigidBody>()
					  .filter()
					  .term_at<JoltBackend>()
					  .src<JoltBackend>()
					  .each([](const flecs::entity e, const spatial::WorldTransform& wt, JoltBackend& sys) {
						  if (sys.HasBody(e.id())) {
							  sys.SetBodyTransform(e.id(), PhysicsTransform::FromMatrix(wt.matrix));
						  }
					  });

	// === SYSTEM: Push a changed WorldTransform to its body ===
	// Catches a WorldTransform written in place (no set, so PhysicsSetBodyTransform doesn't see it). Change detection
	// watches WorldTransform only: RigidBody is a filter term, which it ignores (a plain with<RigidBody>() is an InOut
	// term and would count). A RigidBody set reaches the body through PhysicsSyncBody and must not teleport it, or a
	// kinematic body without PhysicsVelocity (whose WorldTransform isn't written back) would snap back to a stale one.
	std::ignore = world.system<const spatial::WorldTransform>("PhysicsSyncToBackend")
					  .with<RigidBody>()
					  .filter()
					  .kind(flecs::OnValidate)
					  .detect_changes()
					  .run([](flecs::iter& it) {
						  auto& sys = it.stage().get_mut<JoltBackend>();

						  while (it.next()) {
							  if (!it.changed()) {
								  continue;
							  }

							  const auto wt_array = it.field<const spatial::WorldTransform>(0);

							  for (const size_t i : it) {
								  flecs::entity e = it.entity(i);
								  const PhysicsTransform phys_transform =
									  PhysicsTransform::FromMatrix(wt_array[i].matrix);
								  sys.SetBodyTransform(e.id(), phys_transform);
							  }
						  }
					  });

	std::ignore =
		world.system<const spatial::WorldTransform, const PhysicsVelocity, const RigidBody>("PhysicsSyncFromBackend")
			.kind(flecs::PostUpdate)
			.run([](flecs::iter& it) {
				auto& sys = it.stage().get<JoltBackend>();

				while (it.next()) {
					auto wt_array = it.field<const spatial::WorldTransform>(0);
					auto vel_array = it.field<const PhysicsVelocity>(1);

					for (const size_t i : it) {
						auto [pos, rot, lin_vel, ang_vel] = sys.GetPhysicsSyncResult(it.entity(i).id());
						// We must use const_cast to modify the WorldTransform so it won't trigger a modified event and cause a feedback loop.
						// The modified event is triggered by the PhysicsSyncToBackend system, which will update the physics body in the backend.
						auto& wt = const_cast<spatial::WorldTransform&>(wt_array[i]);
						wt.position = pos;
						wt.orientation = rot;
						// Preserve scale from TransformPropagation
						wt.ComputeMatrix();

						auto& vel = const_cast<PhysicsVelocity&>(vel_array[i]);
						vel.linear = lin_vel;
						vel.angular = ang_vel;
					}
				}
			})
			.add<ecs::FixedStep>()
			.add<ecs::GameScene>();

	// Writes the character's position to its Transform (never the rotation, which the game owns) and fills
	// CharacterState, the same write-back StepCharacterTick does.
	std::ignore =
		world.system<spatial::Transform, CharacterState>("CharacterSyncFromBackend")
			.with<CharacterBody>()
			.kind(flecs::PostUpdate)
			.each([](const flecs::iter& it, const size_t i, spatial::Transform& local, CharacterState& state) {
				WriteCharacterBack(it.stage().get_mut<JoltBackend>(), it.entity(i).id(), local, state);
			})
			.add<ecs::FixedStep>()
			.add<ecs::GameScene>();

	// === SYSTEM: Distribute collision events ===
	// Per Frame, not per Tick: clears the previous Frame's events and distributes the ones this Frame's Ticks produced.
	// Like PhysicsStep, it reads through its own query, so read<CollisionEvents>() lets a CollisionEvents added earlier
	// in the Frame by a system declaring write<CollisionEvents>() receive this Frame's events.
	std::ignore =
		world.system("PhysicsCollisionEvents")
			.kind(flecs::PostFrame)
			.read<CollisionEvents>()
			.run([](const flecs::iter& it) {
				const auto ecs_world = it.stage();
				auto& sys = ecs_world.get_mut<JoltBackend>();

				// Clear previous frame's events
				ecs_world.query<CollisionEvents>().each([](CollisionEvents& ce) { ce.events.clear(); });

				// Distribute the events of every Tick since the last Frame
				for (const auto events = sys.TakeCollisionEvents(); const auto& event : events) {
					if (auto e_a = ecs_world.entity(event.entity_a); e_a.is_valid() && e_a.has<CollisionEvents>()) {
						e_a.get_mut<CollisionEvents>().events.push_back(event);
					}
					if (auto e_b = ecs_world.entity(event.entity_b); e_b.is_valid() && e_b.has<CollisionEvents>()) {
						e_b.get_mut<CollisionEvents>().events.push_back(event);
					}
				}
			})
			.add<ecs::Pausable>()
			.add<ecs::GameScene>();

#ifdef ENGINE_PHYSICS_DEBUG_RENDERER
	// Jolt's debug renderer is one process-global (DebugRenderer::sInstance), so only a world that draws installs it.
	// A headless world (a server beside a client) never creates one, so it never clears the one another world set.
	if (ecs::HasSingleton<render::RendererRef>(world) && world.get<render::RendererRef>().ptr != nullptr) {
		InstallDebugRenderer(world, physics);
	}
#endif

	ecs::Log(world).info("[JoltModule] Initialized Jolt physics backend");
}

} // namespace engine::physics::jolt
