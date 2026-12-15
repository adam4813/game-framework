# Physics System

Concise Jolt Physics integration with Flecs ECS using standard C++ headers/sources.

## Structure

- **physics_types.hpp** — Core physics types, enums (MotionType, ShapeType, etc.), and data structures
- **physics_components.hpp** — ECS components (RigidBody, CollisionShape, PhysicsVelocity, etc.)
- **physics_module.hpp/cpp** — Flecs system registration, ECS integration, and physics-world setup
- **physics_queries.hpp/cpp** — `Raycast`, `RaycastAll`, the shape casts and the overlaps (see Queries); no Jolt
  types in the API
- **collision_layers.hpp/cpp** — the `CollisionLayers` registry: built-in and game-defined layers by name (see
  Collision layers)
- **physics_script_bindings.hpp/cpp** — the queries' AngelScript bindings, `Layer_*` constants and layer-name lookups
- **jolt/jolt_backend.hpp/cpp** — Low-level Jolt API wrapper (physics shape/body creation, stepping, queries)
- **jolt/jolt_module.hpp/cpp** — Jolt-specific Flecs systems (sync, step, collision events)
- **jolt/character_step.hpp/cpp** — `RestoreCharacter` and `StepCharacterTick` (put one character back to a given
  state, then step it one Tick at a time, for replay) and the input and write-back helpers they share with
  `PhysicsStep` and `CharacterSyncFromBackend`
- **jolt/jolt_debug_renderer.cpp** — Debug visualization support
- **physics.hpp** — Main public API header

## Usage

```cpp
// Create physics module (registers physics-world setup and observers)
engine::physics::PhysicsModule physics_module(world);

// Additionally creates Jolt physics systems (lives in jolt_module.cpp). The simulation ones are FixedStep: each runs
// once per fixed Tick with the fixed dt (engine/fixed_step/README.md), so drive the world with fixed_step::RunFrame.
// - PhysicsApplyForces — applies PhysicsForce components each Tick
// - PhysicsApplyImpulses — applies PhysicsImpulse components and removes them
// - PhysicsStep — steps the characters and the world once per Tick
// - PhysicsSyncToBackend — pushes a WorldTransform written in place to its body (change detection, per Frame)
// - PhysicsRemoveBody — removes bodies when RigidBody removed (OnRemove observer)
// - PhysicsSyncFromBackend — syncs dynamic bodies back from Jolt
// - PhysicsCollisionEvents — each Frame, distributes the collision events of that Frame's Ticks to entities
```

## RigidBody + CollisionShape — Required Pair

`RigidBody` and `CollisionShape` are a **required pair** — a physics body cannot be created without both:

- `CollisionShape` **must** be present when `RigidBody` is added, **or** added immediately after in the same
  deferred command batch.
- If `RigidBody` is added without a `CollisionShape`, a warning is logged and body creation is **deferred** until
  `CollisionShape` is set (handled by `PhysicsSyncBodyOnCollisionShape`).
- `CollisionShape` *can* exist without `RigidBody` (e.g. trigger volumes or shapes awaiting attachment).

In JSON level files, always author both components on the same entity:

```json
"rigid_body": { "motion_type": "static" },
"collision_shape": { "type": "box", "box_half_extents": [0.5, 0.5, 0.5] }
```

A rigid body's shape sits at `CollisionShape.offset` (and `rotation`, C++ only) from the entity origin, for every shape
type; the body's position stays the entity's. A character's capsule uses `offset` too, to put its origin at the feet
(see below).

### Gravity on rigid bodies

A dynamic `RigidBody` on an entity with `Gravity` accelerates by that `acceleration` instead of the world gravity, so
one component drives bodies and characters under localized gravity. Each step, before the simulation, the body's Jolt
gravity factor is set to 0 and `mass * acceleration * gravity_scale` is applied as a force, so the acceleration doesn't
depend on mass and `gravity_scale` still scales it. `use_gravity: false` turns it off, as for world gravity.

- Setting `Gravity` on a live body, or changing it, takes effect on the next step and wakes the body.
- Removing `Gravity` returns the body to the world gravity (`use_gravity` / `gravity_scale`).
- A body without `Gravity` behaves as before. Kinematic and static bodies ignore it.
- Gravity volumes and zones aren't built in: a game sets and removes `Gravity` as bodies enter and leave them.

### Changing a body after creation

Setting `RigidBody` or `CollisionShape` again (from C++, a script or the REST API) reaches the existing body:

- **Same values as last applied:** nothing happens. Repeated sets during a scene load are free.
- **In place** (the body keeps its identity, position and velocity): `motion_type` among dynamic, kinematic and
  static (a body created kinematic or dynamic can go static and back), `layer`, `collision_mask`, `friction`,
  `restitution`, `linear_damping`, `angular_damping`, `use_gravity` / `gravity_scale`, `enable_ccd` and `mass`
  (inertia is recomputed from the shape, as at creation).
- **Recreated** at its current position, keeping its linear and angular velocity: any `CollisionShape` change, and a
  body created static becoming kinematic or dynamic (Jolt creates static bodies without the motion data that needs).
- If the recreated body's shape can't be built (e.g. a mesh collider on a body set to dynamic), the error is logged
  once and the old body keeps its shape, and stays static if it was created static, but takes the rest of the change.
  Setting the same values again doesn't retry; a different shape does.
- A dynamic body gets `PhysicsVelocity` if it lacks one. A body set to static stops where it is.
- Moving a body is a `Transform` set (a teleport), not a `RigidBody` set. A `RigidBody` set never moves the body: only
  a changed `WorldTransform` (set, or written in place by a system) is pushed to Jolt.
- **Kinematic bodies and write-back:** only a body with `PhysicsVelocity` has its `WorldTransform` written back from
  Jolt each Tick (dynamic bodies get one automatically). A kinematic body the game drives through `Transform` stays
  ECS-authoritative and needs none. One that Jolt moves by velocity (`PhysicsVelocityOverride`) needs a
  `PhysicsVelocity` too, or its `WorldTransform` stays where it was last set while the body moves on.

### Mesh colliders

A `mesh` shape makes a loaded model solid. It collides against every triangle of every mesh in the file, with each
node's transform applied (so a multi-node `.glb` comes out assembled):

```json
"rigid_body": { "motion_type": "static" },
"collision_shape": { "type": "mesh", "mesh_path": "models/room.glb" }
```

- `mesh_path` is read only when `type` is `mesh`. Level JSON resolves it against the asset directory with
  `assets::ResolveAsset` (`engine/assets/assets.hpp`, the same call the level's `mesh` key uses), so a level can use the same
  string for `mesh` and `collision_shape`. C++ and script authors pass a path in the form `ResolveAsset` produces; the
  collider does not resolve it again.
- **Static bodies only.** A mesh on a dynamic or kinematic body logs an error and creates no body.
- A missing or unreadable file, or one with zero triangles, logs one error naming the entity and path and creates no
  body. A `convex_hull` shape has no vertex source yet, so it logs instead of becoming a box.
- Entities with the same `mesh_path` share one built shape (cached until the backend shuts down).
- `CollisionShape.offset` and `rotation` are honored. `Transform.scale` on a mesh is **unsupported**.
- The shape keeps the file's winding. A `CharacterVirtual` collides with back faces, but rigid bodies collide
  one-sided, so check that a converted asset faces into the room.
- The triangles come from the file's mesh Asset (`assets::LoadMesh`, its `MeshAsset` positions and indices), the one
  import the model's bounds and drawing read too. Static nodes' transforms are baked in; a skinned mesh collides in its
  bind pose. The glTF importer needs no window or GPU, so a headless server builds the same collision world.



```cpp
auto entity = world.entity();
entity.set<engine::components::Transform>({{0, 1, 0}});
entity.set<engine::components::WorldTransform>({{0, 1, 0}, glm::quat(1,0,0,0), {1,1,1}, glm::mat4(1)});

entity.set<engine::physics::RigidBody>({
    .motion_type = engine::physics::MotionType::Dynamic,
    .mass = 1.0F,
    .friction = 0.5F,
    .restitution = 0.3F
});

entity.set<engine::physics::CollisionShape>({
    .type = engine::physics::ShapeType::Box,
    .box_half_extents = {0.5F, 0.5F, 0.5F}
});
```

## Character body

A walking character is a capsule `collision_shape` plus `character_body`, backed by Jolt's `CharacterVirtual`. It is
not a rigid body: pairing it with a `rigid_body`, or with a non-capsule shape, logs an error and creates no character.

```json
{"name": "Player", "components": {
  "character_body": {"max_slope_deg": 50, "step_height": 0.4, "stick_to_floor": 0.5, "mass": 70,
                     "layer": "player", "inner_body": true},
  "collision_shape": {"type": "capsule", "capsule_radius": 0.4, "capsule_height": 1.0, "offset": [0, 0.9, 0]},
  "gravity": {"acceleration": [0, -9.81, 0]},
  "transform": {"position": [0, 1, 0]}
}}
```

| Component | Role |
|---|---|
| `CharacterBody` | Authored: max slope (degrees), step height, stick-to-floor distance, mass (defaults are Jolt's), `layer` (default `player`), `inner_body` (default `true`) and `push_strength` (newtons, default 0: no pushing, see **Pushing bodies**). |
| `CharacterMove` | Runtime input. The game writes `velocity` each frame; only the part perpendicular to up is used, except under zero gravity, where all of it is (free movement). `jump_speed` (m/s along up) is a one-shot jump request, see **Jump**. Absent means zero. |
| `Gravity` | Authored. The one acceleration an entity feels; up is `-normalize(acceleration)`, or world Y when it's zero. Absent means `PhysicsWorldConfig.gravity`. Read by characters and by dynamic rigid bodies, see **Gravity on rigid bodies**. |
| `CharacterState` | Runtime, added with `CharacterBody`: `grounded`, `ground_entity`, `ground_normal`, `velocity`. |

`CollisionShape.offset` is the capsule center relative to the entity origin (put the origin at the feet by offsetting
half the height plus the radius), expressed in the character's up-aligned frame.

**Step order**, per substep inside `PhysicsStep`, before `PhysicsSystem::Update`:

1. Project `CharacterMove.velocity` onto the plane perpendicular to up.
2. Vertical speed resets to 0 when grounded and not moving away from the ground; gravity adds `gravity * dt`.
3. `SetLinearVelocity`, then `ExtendedUpdate` (stick to floor, walk stairs).

**Jump:** set `CharacterMove.jump_speed` to the speed (m/s) along up to leave the ground at. The next step applies it
only when the character is grounded (it replaces the resting vertical speed, so the usual gravity then arcs it back
down; the apex is `jump_speed^2 / (2 * |gravity|)`) and then resets the field to 0 in place, whether or not it jumped, so
a request made in the air is dropped rather than saved for the landing. Set it for one Tick per jump. Up is `Gravity`'s,
so a jump follows a tilted or per-entity gravity. Under free movement (zero gravity) there is no ground to leave and
the request is ignored. It goes through the same step as `velocity`, so `StepCharacterTick` replays it identically:
set `jump_speed` before the replayed step that jumped. Double jump, coyote time and variable height are up to the game.

**Free movement:** under zero gravity (`Gravity` or, without one, `PhysicsWorldConfig.gravity`), steps 1 and 2 give
way to `CharacterMove.velocity` whole, so the character moves along every axis at the velocity asked, and holds still
without one. It still collides and walks stairs, but doesn't stick to the floor, so it can lift off. A game turns it
on for one character by setting a zero `Gravity` (a fly or build mode) and off by removing it. A system that adds or
removes it declares `.write<Gravity>()` so the change reaches the same Tick's step (see **Changes made by a system
earlier in the Tick**).

After the step, `CharacterSyncFromBackend` (PostUpdate) writes the position to `Transform.position` and fills
`CharacterState`. It never writes `Transform.rotation`.

**Teleport:** `CharacterTeleport` compares `Transform.position` to the position last written back; a difference moves
the character there. Rotation is ignored, so a game can drive facing every frame.

**Replay** (re-simulating a predicted character after a correction): put it back to the Server's state with
`RestoreCharacter`, then step it alone, one Tick per call, with `StepCharacterTick` (both in `jolt/character_step.hpp`,
exported by `engine/engine.hpp`).

- `RestoreCharacter(character, position, velocity)` moves the character, re-detects its ground contacts, and writes the
  position to `Transform` and the ground state and velocity to `CharacterState`. Writing `Transform` is what keeps the
  next Tick's `CharacterTeleport` from moving it back to where it was. The part of the velocity along up survives the
  next step; `CharacterMove` replaces the planar part. Under free movement `CharacterMove` replaces all of it.
- `StepCharacterTick(character)` runs the same movement update and write-back as `PhysicsStep` and
  `CharacterSyncFromBackend` (they share `MakeCharacterStepInput` and `WriteCharacterBack`), so a replayed character
  lands where a Tick would put it. It steps no other character or body and doesn't advance the Tick counter.

```cpp
engine::physics::RestoreCharacter(player, server.position, server.velocity);
for (const auto& input : inputs_since_server_tick) {
    player.set<engine::physics::CharacterMove>({.velocity = input.move});
    engine::physics::StepCharacterTick(player);
}
```

Call the pair outside `progress()`, or from an immediate system in the Tick before `PhysicsStep` (e.g. a FixedStep
system with `.kind(flecs::OnLoad).immediate()`); that Tick's `PhysicsStep` then steps the character once more from where
the replay left it. Inside the system, replay on the real world (`it.world().entity(player)`), which an immediate system
may write. `it.entity(i)` and `it.stage()` still queue, so each `set<CharacterMove>` through them waits in the command
queue and the steps replay the old input. Never call them from a `multi_threaded` system: they share the physics step's temp allocator,
which is only safe while no other thread is in the backend.

**Character-vs-character:** every character is registered with the backend's `CharacterVsCharacterCollisionSimple` set
(and removed from it when its `CharacterBody` or `CollisionShape` goes), so characters block each other with or without
an `inner_body`. The `collision_mask` rule applies to these contacts too. A character's velocity doesn't carry another
one: walking into a standing character stops you, it doesn't shove it (pushing is up to the game). Pushing
dynamic bodies is separate (see Pushing bodies).

- **Replay limit:** `StepCharacterTick` steps one character and treats every other character as fixed at its current
  state (it neither moves them nor restores them). A game that predicts one character against interpolated others
  therefore replays against where the others are now, not where they were at the replayed Tick.

**Inner body:** with `inner_body` (the default), the character also gets a kinematic body in the physics system: the
same capsule and offset as its `CollisionShape`, on `CharacterBody.layer`, carrying the entity as user data. It gives
the character presence:

- Raycasts hit it (see Queries) and report the character's entity.
- Dynamic bodies bounce off it.
- It follows every move: each step, a teleport (`CharacterTeleport` / `SetCharacterPosition`) and a replayed
  `StepCharacterTick`.
- Contacts with it reach `CollisionEvents` like any body's.

Set `"inner_body": false` to let rays and other characters pass through a character. `CharacterBody` is read once,
when the character is created (it has both `CharacterBody` and its `CollisionShape`), so changing `layer` or
`inner_body` afterwards does nothing.

**Pushing bodies:** a character walking into a dynamic `RigidBody` pushes it when `CharacterBody.push_strength` is
above 0 (newtons, the most force it shoves with; Jolt's `CharacterVirtual` contact handling gives the body an impulse
of at most `push_strength * dt` per step, so a heavy body barely moves under a weak character). The default 0 pushes
nothing: dynamic bodies are obstacles, as before. Only dynamic bodies are pushed; static and kinematic ones, and
other characters, aren't. Read once, when the character is created.

- **Replay limit:** pushing changes other bodies' state, which replay doesn't restore. `StepCharacterTick` applies no
  pushes: a replayed character is blocked by a body where it stands now, but doesn't move it. The Tick's own
  `PhysicsStep` pushes as usual, so a game replaying a character over a body it pushed sees the character blocked at
  the pushed body's current position.

Out of scope: a character being pushed by dynamic bodies, and saving or restoring `CharacterVirtual`
state beyond position and velocity.

## Collision layers

`RigidBody.layer` and `CharacterBody.layer` put a body on a `CollisionLayer`, named in level JSON (`"layer": "Enemy"`).
A rigid body defaults to `Default`, a character to `Player`.

**The registry.** A world's layers live in the `CollisionLayers` singleton (`collision_layers.hpp`), which maps each
name to an index, and so to a mask bit (`LayerBit`). Every world starts with the five built-in layers at fixed indices:
`Default` 0, `Player` 1, `Enemy` 2, `Obstacle` 3, `Trigger` 4 (the named `CollisionLayer` values). A game adds its own:

```cpp
const auto pickup = engine::physics::RegisterCollisionLayer(world, "Pickup"); // std::expected<CollisionLayer, error>
coin.set<RigidBody>({.layer = *pickup, .collision_mask = LayerBit(CollisionLayer::Player)});
```

```json
{"singletons": {"collision_layers": ["Pickup", "Water"]},
 "entities": [{"name": "Coin", "components": {"rigid_body": {"layer": "Pickup", "collision_mask": ["Player"]}, ...}}]}
```

- **Names** compare case-insensitively (`"enemy"` and `"Enemy"` are the same layer) and are identifiers: a letter or
  `_`, then letters, digits or `_`. Registering a name again returns its layer, so a level loaded twice is harmless.
  A game layer takes the next free index, in registration order.
- **At most 32 layers** (`kMaxCollisionLayers`), the 5 built-in ones included, because a mask is 32 bits. Jolt's object
  layer isn't the limit: the backend encodes it as layer * 2 + moving bit (64 object layers on the 2 broad-phase layers,
  non-moving and moving), far inside its 16 bits. Registering a 33rd layer, or a name that isn't an identifier, fails
  with a message naming the layer, which is also logged.
- **Unknown names are load errors.** A level whose `layer` or `collision_mask` names a layer nobody registered logs an
  error naming the layer and the entity. The body keeps its default layer, and the mask drops that name. The level's
  `collision_layers` singleton loads before its entities, so they can name what it registers.
- **C++** uses `CollisionLayer` values: the named built-ins, or what `RegisterCollisionLayer` and `FindCollisionLayer`
  return. A layer index outside 0 to 31 written from a script or the REST API puts the body on `Default`, with an error.
- **Reflection:** registering a layer adds its name to `CollisionLayer`'s reflected constants, so the Explorer, the REST
  API and serialized components show `"layer": "Pickup"`. Register before anything serializes a body on that layer.
- **Scripts** use `Layer_*` constants for the built-in layers, and `CollisionLayerIndex("Pickup")` /
  `CollisionLayerBit("Pickup")` for any layer (see `docs/script-api-reference.md`).

Jolt's own pair filter looks only at the moving bit. The mask rule below sits on top of it.

### Collision masks

`RigidBody.collision_mask` and `CharacterBody.collision_mask` are `LayerBit` masks of the layers a body collides with.
In level JSON, write an array of layer names (`"collision_mask": ["Default", "Obstacle"]`) or a raw integer. The
default is every layer, game layers included, so nothing changes until a mask is narrowed.

- **Symmetric.** Two bodies collide only when each one's mask includes the other's layer. A body whose mask excludes
  another's layer passes through it, and the other body isn't blocked by it either, whichever side holds the mask.
- **Applies to** dynamic, kinematic and static bodies (a static floor with a narrowed mask lets bodies through), and to
  characters: the `CharacterVirtual` contacts and its inner body use the character's layer and mask, so the same rule
  decides whether a character is blocked by a body, a floor or another character.
- **Mechanism.** The backend keeps each entity's layer and mask and rejects the contact in Jolt's contact validation
  (bodies) and the character contact listener (characters). Broad-phase pairs aren't pruned by mask, so a heavily
  masked body still costs a narrow-phase test against what it ignores.
- **Updates.** A `RigidBody` mask change applies to the live body. A `CharacterBody` is read once, when the character
  is created.
- **Queries are separate.** Queries filter with `RaycastFilter::layer_mask`, a mask of the same layer bits; they don't
  read a body's `collision_mask`. The default mask is every layer but `Trigger`, so queries hit game layers unless
  told not to.

## Collision events

An entity with `CollisionEvents` receives, each Frame, a `CollisionInfo` (both entities and the contact points) for
every body it started touching in that Frame's Ticks. `PhysicsCollisionEvents` (PostFrame) clears the previous Frame's
list first, so a Frame that ran no Tick leaves it empty.

- **Order:** sorted by `(entity_a, entity_b)`, so a Frame's events come in the same order on every run and replay,
  whatever the timing of the threads that found them. One pair's events from several Ticks keep their Tick order. Two
  events for one pair in one Tick (contacts between sub-shapes of a compound) keep the order they arrived in.
- **Threads:** Jolt reports contacts from its job threads, several at once, so the backend records them under a lock.
  `JoltBackend::TakeCollisionEvents` takes the same lock and may run at any time, during a step or not.

## Threading

Jolt is multi-threaded inside its step; everything the ECS does with it is single-threaded. The two never overlap:

- **Jolt's job threads.** Each backend owns a `JobSystemThreadPool` of `hardware_concurrency() - 1` threads (at least
  1). They work only inside `PhysicsSystem::Update`, which `PhysicsStep` calls once per Tick and which returns when
  the step is done. Jolt calls the contact listener and its contact validation (the mask rule) from them, several at
  once. Those callbacks only read the per-body layer and mask table, which the main thread writes between steps, and
  record collision events under the backend's lock (see **Collision events**).
- **The main thread.** Every Flecs system and observer that touches `JoltBackend` runs here: the FixedStep simulation
  systems (`PhysicsApplyForces`, `PhysicsApplyImpulses`, `PhysicsApplyVelocityOverrides`, `CharacterTeleport`,
  `PhysicsStep`, `PhysicsSyncFromBackend`, `CharacterSyncFromBackend`), the per-Frame ones (`PhysicsSyncToBackend`,
  `PhysicsCollisionEvents`, the debug drawing) and the body and character observers that add, change and remove them.
  None is `.multi_threaded()`, so Flecs runs them on the main thread even in a world with `set_threads(n)`, and an
  observer fires where its command merges, which is the main thread too. The character update
  (`CharacterVirtual::ExtendedUpdate`, and so the character contact listener) runs here as well, inside `PhysicsStep`
  before `PhysicsSystem::Update`.

Keep it that way. The backend's body bookkeeping, mask table, temp allocator and recorded debug rays take no lock, so
a `.multi_threaded()` system must not call into physics: not the queries (raycasts, shape casts, overlaps), not
`RestoreCharacter` / `StepCharacterTick`. Setting a physics component from one is fine, since the command merges, and
fires the observer, on the main thread. Gather what a worker needs in a main-thread system first.

Physics adds no rule of its own for component registration: every type is registered before use, and an unregistered
one panics at first use (`CODING_STANDARDS.md`, "Registration and reflection").

## Changes made by a system earlier in the Tick

Inside `progress()` a system's commands are deferred. A `set` of a component the entity already has lands in place at
once, but adding or removing a component waits for the next merge. `PhysicsStep` and `PhysicsCollisionEvents` read
through their own queries and declare those reads (`read<>()` terms), so the pipeline merges before them when an
earlier system declares that it writes one of these components:

| Reader | Declared reads |
|---|---|
| `PhysicsStep` (Tick) | `CharacterBody`, `CharacterMove`, `Gravity`, `RigidBody` |
| `PhysicsCollisionEvents` (Frame) | `CollisionEvents` |

So a system that adds or removes one of them before the reader runs **declares the write** with `.write<T>()`:

```cpp
world.system("StartFlying")
    .kind(flecs::PreUpdate)
    .write<engine::physics::Gravity>()
    .write<engine::physics::CharacterMove>()
    .run(/* add a zero Gravity and an upward CharacterMove */)
    .add<engine::ecs::FixedStep>();
```

Then that Tick's `PhysicsStep` steps the character with them, as `StepCharacterTick` (which runs undeferred) does.
Without `.write<T>()` the pipeline sees no write and doesn't merge, so the change reaches the step one Tick late and a
replay of that Tick disagrees with it. A system that only `set`s a component already present needs no annotation.

The other physics systems (`CharacterTeleport`, `PhysicsSyncToBackend`, `PhysicsSyncFromBackend`,
`CharacterSyncFromBackend`) match their components as query terms, which the pipeline already sees.

## Queries

`physics_queries.hpp` (included by `physics.hpp`) casts rays against the bodies and character inner bodies of a world:

```cpp
using namespace engine::physics;
const Ray aim{.origin = eye, .direction = forward, .max_distance = 50.0F};

if (const auto hit = Raycast(world, aim, {.ignore = std::span{&self, 1}})) {
    // hit->entity, hit->hit_point, hit->normal, hit->distance
}
for (const RaycastResult& hit : RaycastAll(world, aim, {.layer_mask = LayerBit(CollisionLayer::Enemy)})) { ... }
```

- **`Raycast`** returns the closest hit, or `std::nullopt`. **`RaycastAll`** returns every hit, sorted by distance, one
  per body (the nearest, for a mesh or compound the ray crosses more than once).
- **`RaycastResult`**: `entity`, `hit_point`, the surface `normal` there, and `distance` along the ray.
- **The ray:** `direction` is normalized for you. A zero-length direction or `max_distance <= 0` hits nothing. A ray
  starting inside a convex shape hits it at distance 0 (Jolt's default), with the normal facing back along the ray.
- **`RaycastFilter`**: `layer_mask` (`LayerBit`s, default every layer but `Trigger`, i.e. `kDefaultRaycastMask`) and
  `ignore`, a span of entities to pass through. Nothing is ignored implicitly, not even the caller.
- **Timing:** a query sees the bodies as of the last finished Tick, with no interpolation (a body teleported since,
  by setting its `Transform`, is seen where it was moved). Call it from any main-thread system or from outside
  `progress()`, never from a `.multi_threaded()` one (see **Threading**); a query made while `PhysicsStep` steps the
  world logs an error and hits nothing.
- A world without physics hits nothing.

### Shape casts and overlaps

The same header sweeps or places a shape instead of a ray. Every one takes the same `RaycastFilter`.

```cpp
// Would a 0.4 m ball get through? Where does it stop?
if (const auto hit = SphereCast(world, aim, 0.4F, filter)) { /* same RaycastResult as Raycast */ }
const auto blocked = CapsuleCast(world, aim, /*radius*/ 0.3F, /*height*/ 1.2F, filter);

// What does a blast, a melee swing or a trigger zone reach?
for (const flecs::entity_t e : OverlapSphere(world, blast_center, 3.0F, filter)) { ... }
OverlapCapsule(world, center, 0.3F, 1.2F, filter);
OverlapBox(world, center, half_extents, rotation, filter);
```

- **`SphereCast` / `CapsuleCast`** return the first body the swept shape touches, or `std::nullopt`, as a
  `RaycastResult`: `distance` is how far the shape's center traveled along the ray, `hit_point` the contact point (off
  the ray, on the shape's surface), and `normal` the hit surface's normal there. A shape that starts touching a body
  hits it at distance 0, with the normal pointing out of the body the shortest way.
- **`OverlapSphere` / `OverlapCapsule` / `OverlapBox`** return every entity whose body touches the shape, once each,
  sorted by entity id (so the order doesn't change between runs). Touching counts. A shape inside a mesh collider, or
  behind its triangles, overlaps it.
- **Capsules are upright** (axis along world Y), and `height` is the cylinder part, as in `CollisionShape.capsule_height`,
  so a query capsule matches a character's. Only `OverlapBox` takes a rotation.
- A degenerate ray, or a radius, height or half extent `<= 0`, hits and overlaps nothing.
- They hit character inner bodies (not characters without one), as rays do, and debug drawing draws them (see
  **Debug drawing**).

Scripts call the same queries (`Raycast`, `RaycastAll`, `SphereCast`, `CapsuleCast`, `OverlapSphere`, `OverlapCapsule`,
`OverlapBox`, the last axis-aligned); see `docs/script-api-reference.md`.

## Debug drawing

The debug render key (`input::kDebugRenderKey`) toggles physics debug drawing in a world with a Renderer. While it's on,
every body draws as a wireframe, and every query (C++ or script) draws:

- **`Raycast` / `RaycastAll`:** the ray from its origin to the nearest hit in green, and on past it to `max_distance`
  in gray; a miss draws its whole length in yellow. A small red cross at each hit point, and the surface normal there
  as a cyan line, 0.5 m long.
- **`SphereCast` / `CapsuleCast`:** the shape's center path, colored as a ray's, and the shape as a wireframe at the
  start and where it stopped (at `max_distance` on a miss), green on a hit and yellow on a miss. The contact point
  gets the red cross and cyan normal.
- **`OverlapSphere` / `OverlapCapsule` / `OverlapBox`:** the shape as a wireframe, green when it touched anything and
  yellow when not, and a red box around the world-space bounds of each body it touched.

The lines are depth-tested 3D lines (the render module's `LineQueue`, see `engine/render/README.md`, "3D lines"), so
geometry in front hides them. `PhysicsDebugRender` queues them in `PreStore`, once per Frame. A frame shows the queries
made since the previous frame; when none were, it keeps showing the last ones, so a one-off query (a click, a single
Tick) stays visible until the next one. Turning debug drawing off drops them.

## Several physics worlds in one process

Each Flecs world that imports `physics` gets its own `JoltBackend` (its own `PhysicsSystem`, bodies and characters),
so a client can run a server world beside its own. Worlds can be created and destroyed in any order, on one thread.

- **Jolt's process globals are set up once per process.** The allocator hooks, `Factory`, type registration and
  default physics material are global in Jolt. The first backend to `Initialize` sets them up, and they're torn down
  at process exit (a static guard's destructor), never when a world shuts down. So tearing down one world never pulls
  them out from under another, and a world created after every other is gone reuses them. That's how Jolt expects
  them used, and registering again after `UnregisterTypes` crashes on WASM.
- **Only a world that draws installs the debug renderer.** Jolt has one global `DebugRenderer` (`sInstance`), so the
  module creates the adapter and the `PhysicsDebugRender` / `PhysicsDebugRenderSync` systems only when the world has a
  Renderer (`render::RendererRef`). A headless world (a server, the tests) never creates or clears it. Two worlds that
  draw in one process aren't supported.
- **`ENABLE_PHYSICS_DEBUG_RENDERER`** (CMake option, default ON) compiles the engine's debug renderer out when OFF, so a
  headless program carries no physics rendering code. It strips the engine side only (gated by
  `ENGINE_PHYSICS_DEBUG_RENDERER` in `jolt/jolt_debug_config.hpp`). Jolt's own `JPH_DEBUG_RENDERER` comes from how vcpkg
  built the library (the `debugrenderer` feature, absent on Emscripten) and changes Jolt's class layouts, so it can't be
  switched off from the engine's CMake.

## Flecs System Registration Patterns

All systems follow Flecs 4.x best practices:

### Physics-world setup (physics_module.cpp)
- World-level observer for seeding physics metadata, state tracking

### Jolt-specific systems (jolt_module.cpp)

1. **Per-entity systems** (`.each()`):

- PhysicsApplyForces
- PhysicsApplyImpulses
- PhysicsSyncFromBackend

2. **Global systems** (`.run()` with singleton access):

- PhysicsStep
- PhysicsCollisionEvents

3. **Observers** (event-based):

- PhysicsSyncBody (OnSet RigidBody — creates the body if CollisionShape is already present, or updates an existing one;
  see "Changing a body after creation")
- PhysicsSyncBodyOnCollisionShape (OnSet CollisionShape + has RigidBody — creates the body, or recreates it with a
  changed shape)
- PhysicsSetBodyTransform (OnSet WorldTransform + has RigidBody — moves the body to the seeded transform; setting a
  rigid body's `Transform` teleports it)
- PhysicsRemoveBody (OnRemove)

4. **Change detection** (`.detect_changes()`):

- PhysicsSyncToBackend (OnValidate — pushes a `WorldTransform` written in place to its body; watches `WorldTransform`
  only, so a `RigidBody` set doesn't teleport the body)

Systems run in `OnUpdate` (logic) or `OnStore` (debug rendering), scoped to `scene::GameScene` via
`.add<scene::GameScene>()` on the system entity, with proper ordering for the physics simulation pipeline.
