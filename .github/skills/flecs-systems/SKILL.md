---
name: flecs-systems
description: >
  How this framework writes Flecs 4.x C++: component registration, systems, singletons, observers, phases and
  pipeline tags, scene Load/Unload, test worlds, and the gotchas behind Flecs asserts and crashes. Use whenever writing
  or changing Flecs code, or debugging a Flecs assert or crash.
---

# Flecs in this framework

The engine is on Flecs **4.2.0** (from the `vcpkg.json` baseline). The rules (what a
component, system or scene must be) live in `CODING_STANDARDS.md`, "ECS (Flecs 4.x)". This skill is the how: the
engine's idioms for following them, and the gotchas that have crashed real runs. Check every gotcha that touches the
code you're writing.

Upstream reference: [Systems](https://www.flecs.dev/flecs/md_docs_2Systems.html),
[Registration](https://www.flecs.dev/flecs/EntitiesComponents.html#registration).

## Registration comes first

The build defines `FLECS_CPP_NO_AUTO_REGISTRATION`: any C++ call that names a type the world hasn't registered
(`set`, `add`, `has`, `try_get`, `get`, a `system<T>` / `observer<T>` / `query<T>`, `with<T>`) panics with
`component 'T' must be registered before use`. Test builds keep the assert in Release (`FLECS_KEEP_ASSERT`); shipping
builds compile it out, where a missed registration is undefined behavior. So a type's `world.component<T>()` runs
before **anything** can reach it, tags, singletons and event-only types included.

A module constructor registers in this order:

```cpp
MyModule::MyModule(flecs::world& world) {
	// (1) Register and reflect every type the module owns.
	world.component<Health>().member<float>("current").member<float>("max");
	world.component<Stunned>(); // tag
	world.component<MyState>(); // singleton
	scripting::RegisterComponentForScripts(world, world.component<Health>());

	// (2) Singletons, only after their component<T>().
	world.set<MyState>({});

	// (3) Observers and systems.
}
```

- **Shared registration functions.** When several entry points need the same types (the module, its setup helpers,
  test fixtures), put them in one `RegisterXComponents(world)` and call it from each: `RegisterFarmComponents`. The
  call is idempotent.
- **A setup helper that sets a type registers it.** A helper other modules call from their constructors (say
  `RegisterStatsEmitter`, which runs before `ProfilingModule` is imported) registers what it sets rather than relying
  on import order.
- **A scene's own types** register in `RegisterLoaders` (runs once at startup) or at the top of `Load()`, before the
  spawns and the systems that name them.
- **Optional modules.** Code that runs on worlds with and without some module asks
  `ecs::HasSingleton<T>(world)` / `ecs::IsRegistered<T>(world)` (`engine/ecs/registration.hpp`). A bare `has<T>()` on a
  type that module never registered is itself an assert.
- **Order inside one function.** `world.set<T>()` above the same function's `world.component<T>()` panics. Register
  first, then set.

The panic names the type, so a new one surfaces as a failing test or a dead game; register it where its owner is set
up, not at the crash site.

## Systems

```cpp
world.system<BehaviorTree, core::Blackboard>("BTExecution")
	.kind(flecs::OnUpdate)
	.each([](const flecs::iter& it, const size_t i, BehaviorTree& bt, core::Blackboard& bb) {
		bt.tick_timer -= it.delta_time(); // per-entity state is a component field
		if (bt.tick_timer > 0.0F) return;
		bt.tick_timer = bt.tick_interval;
		const auto& reg = it.stage().get<BTHandlerRegistry>(); // read-only singleton in the body
		TickBTNode(bt.tree, bt.tree.root, it.entity(i), bb, reg, it.delta_time(), bt.node_statuses);
	})
	.add<ecs::Pausable>()       // simulation: stops while paused
	.add<ecs::GameScene>();   // runs in gameplay scenes, not menus
```

- **`each()` for per-entity work; `run()` for singleton or global work.** A `run()` callback is called once per
  matched table and must drive the iterator: `while (it.next()) { ... }`. A task (`world.system("Name").run(...)`,
  no terms) runs once per frame and still loops `it.next()`.
- **Template/parameter parity.** Every type in the template list, including a `.term_at<T>().src<T>()` singleton term,
  is a callback parameter, in order.
- **Singletons.** Read them in the body with `it.stage().get<T>()` / `get_mut<T>()`. To match one as a term, put it in
  the template list and give that term `.src<T>()`; there is no `.singleton()` term method. A component with the
  Singleton trait (`.add(flecs::Singleton)`) may only be set on its own entity, so `world.set<T>()` works and setting
  it on any other entity asserts; a query matches it without `.src<T>()`.
- **Window data comes from singletons**: `window::Canvas`, `window::FrameClock`, `core::AssetRoot`. The debug UI is
  `debug::GetDebugUi(it.stage())`, and a sound is `audio::PlaySound(it.stage(), handle)`. Fetch them from the world each
  time; never capture a backend pointer.
- **State lives in components or singletons**, not `static` locals or captures. Systems are stateless
  (`CODING_STANDARDS.md`); a static is shared across every world in the process, so two test worlds or a client and
  server world corrupt each other. A per-entity timer is a field (`BehaviorTree::tick_timer` above); a global one is a singleton.
- **Time is `it.delta_time()`**: the Frame dt in a Frame pipeline, the fixed dt in a FixedStep system.
- **Structural changes inside a system queue.** `add` / `remove` / `set` through `it.stage()` or `it.entity(i)` are
  commands merged at the next sync point; writing a queried field in place is not. Declare a component you write
  without querying with `.write<T>()` so the sync point lands correctly.
- **`multi_threaded(true)`** only for a system that writes its own query fields and nothing else: no structural
  commands, no ImGui (global context), no physics backend calls (shared temp allocator). `PathRequestSystem` is the
  model.

### Worlds and stages

The **real world** applies changes at once and is read-only while `progress()` runs a system. A **stage** queues
changes until the next merge, always, inside `progress()` or not.

| Expression | Gives |
| --- | --- |
| `it.stage()`, `it.entity(i)`, an `each` callback's entity, and their `.world()` | the stage |
| `it.world()` | the real world: writable in an `.immediate()` system and in an observer, except one run by a system's `emit()`; read-only in any other system |
| an entity from a captured query, or a world or entity kept from setup | the real world |
| `SceneBase::Load`, script `OnInit` / `PreTick` / `Tick` | the real world, writable |
| `SceneBase::Tick` / `Unload`, script `PostTick`, UI callbacks' `widget.world()` | the stage |

- **Use `it.stage()` by default**, reads included. Use `it.world()` to create a system, observer or pipeline, to call
  `set_pipeline`, for raw C APIs that read world storage, and for changes the same code reads back.
- **Re-home a kept entity** before changing it: `it.stage().entity(kept).destruct()`.
- **`world.is_stage()`** tells code that takes either kind whether its changes are queued.
- **An `.immediate()` system still queues** through `it.stage()` and `it.entity(i)`. Only `it.world()` applies at once:
  `it.world().entity(it.entity(i)).set<T>(...)`.

### Phases and pipeline tags

A system gets exactly one `.kind(phase)`; a second silently replaces the first. Within a phase, systems run in
registration order.

| Phase | Use |
| --- | --- |
| `flecs::PreUpdate` | input sampling, UI layout |
| `flecs::OnUpdate` | gameplay, AI, physics, UI interaction, debug panels |
| `flecs::PostUpdate` | per-frame cleanup |
| `flecs::OnStore` | 3D rendering |
| `ecs::OnUI` (`.kind<ecs::OnUI>()`) | push 2D overlays onto `draw2d::DrawList`; depends on `OnStore` |
| `ecs::OnUIFlush` | the UI module draws the 2D list (nothing else draws in 2D); depends on `OnUI` |
| `ecs::OnDebugUI` | the debug UI; depends on `OnUIFlush` |
| `flecs::PostFrame` | end-of-frame bookkeeping (stats emitters, physics debug draw) |

Tags on the system entity pick which pipelines run it (`engine/ecs/pipelines.hpp`):

| Tag | Meaning |
| --- | --- |
| `ecs::Pausable` | Per-Frame simulation; the paused pipeline drops it (ADR 0004). Input, render, UI, audio, debug omit it. |
| `ecs::FixedStep` | Runs on the fixed Tick, not per Frame (ADR 0008). No `Pausable`: pause stops the whole fixed step. |
| `ecs::TickStart` | Runs at the start of each Tick, outside the scene's pipeline; instead of `FixedStep` if it may switch Scene. |
| `ecs::FrameSample` | Samples input once per Frame before the Ticks; runs in every scene, paused or not. |
| `ecs::ServerOnly` / `ecs::RemoteClientOnly` | Runs only in that network role; a world without networking is a Server (`src/engine/networking/README.md`). |
| `ecs::GameScene` / `ecs::MenuScene` | Module-registered system that runs in every gameplay / every menu scene. |
| `.child_of(sceneRoot)` | System a scene's `Load()` creates; runs in that scene only and dies with its root. |

An untagged, unparented system runs in every scene. A scene's identity tag (`ArenaSceneTag`) never goes on a system.
Code that drives a world calls `fixed_step::RunFrame`; `world.progress()` alone runs no Tick.

## Observers

```cpp
world.observer<const KeyOverride>("KeyOverrideNameCheck")
	.event(flecs::OnSet)
	.each([](const flecs::iter& it, size_t, const KeyOverride& keyOverride) { ... });
```

- **Read data on `OnSet`, never `OnAdd`** (ADR 0007): on the real world, `set<T>(v)` fires `OnAdd` with `T`
  default-constructed, before `v` lands. `OnRemove` handles teardown.
- **Tolerate component order.** Level JSON applies components alphabetically, so a sibling the observer reads may not
  exist yet; the sibling's own `OnSet` covers the late case.
- **A term that must not trigger takes `.filter()`.** A plain `with<T>()` counts as read/write access in Flecs 4 C++,
  so the observer also fires on a set of `T`, and a system with `detect_changes()` counts a change to `T`. Write
  `.with<T>().filter()` for a term that only narrows the match (#99 teleported bodies this way).
- **`modified<T>()` on an engine component fires its module's `OnSet`**, which may rebuild meshes or restart
  streaming. Mutate in place without it unless the rebuild is the point.

## Scenes

- **Register scenes in the module constructor; activating the first one there is fine.** `ActivateScene<T>()` runs
  `Load` at once, and the scene module runs it at the root scope, so the module constructor's scope doesn't file the
  scene root under the module (#316: closing the world then destroyed the root twice).
- **`Load()` gets the real world** (ADR 0007), so it can look up and `get_mut<>()` what it just made. `Tick()` and
  `Unload()` get the stage.
- **`Load()` creates one root** (`sceneRoot_ = world.entity("Arena")`) and parents everything, systems included, to
  it. **`Unload()` destroys the root**; hold no `flecs::entity` handle across Unload/Load, since a scene can activate
  again.
- **`WorldTransform` is stale during `Load()`.** `TransformPropagation` fills it only once the world progresses; load
  code reads `Transform`.

## Test worlds

- **A bare `flecs::world`** has nothing registered. A fixture imports the modules the code under test needs
  (`world.import<core::CoreModule>()` registers `std::string`, which reflected string members need), calls the game's
  `RegisterXComponents`, and registers the stray engine types the code touches (`world.component<tilemap::GridPosition>()`)
  when importing their module would drag in too much.
- **A full engine world** is an `EngineContext` with no arguments (headless), plus
  `ctx->GetModuleRegistry().Import(world, {"physics", "tilemap", ...})` for optional modules (`HeadlessWorld` in
  `games/farm/tests/`, `test_support::EngineWorld` in `tests/support/engine_world.hpp`).
- **Release tests catch registration misses** (`FLECS_KEEP_ASSERT`), so the `desktop-test-release` suite is enough; a
  missed type shows as a `fatal: ... must be registered before use` line in the test's output.
- **Only Debug tests catch a write to the real world inside a system.** That assert is in the flecs library, which vcpkg
  builds without `FLECS_KEEP_ASSERT`, so Release and CI pass. After changing a system, run
  `ctest --preset desktop-test-debug`. A test's own systems need `it.stage().entity(captured)` too.

## Gotchas

Each of these has crashed or silently corrupted a real run.

- **A write to the real world inside a system asserts** in Debug (`!(world->flags & EcsWorldReadonly)`) and corrupts
  storage in a build without asserts. Use `it.stage()`, and re-home kept entities (see "Worlds and stages").
- **A stage passed to a raw C API that reads world storage** (`ecs_get_entities`, ...), or used to create a system,
  observer or pipeline, asserts (`hdr->type == ecs_world_t_magic`). Pass `it.world()`; code handed either one resolves
  it with `ecs_get_world(world.c_ptr())`.
- **`emit()` in a system applies its observers' changes on the spot**, though the world is read-only there:
  `flecs_commit` asserts in Debug, and Release moves entities under the running systems. Use `.enqueue()`, which runs
  the observers at the merge (and at once on the real world). `emit()` is fine when every observer only writes
  components in place.
- **What an observer queues during a merge is applied before the rest of the batch**, right after the change that
  triggered it. An observer can't wait for "the end of the batch" by adding a tag and reacting to it: the Asset
  refcount did, and destroyed an Asset whose next user was queued a few commands later. Leave the decision to a system
  that runs after the merge (`DestroyUnusedAssets`).
- **A stage kept for later never applies on its own.** `flecs::world(button.world())` captured in a
  `DeferredTaskQueue` task still queues until some later merge, so code after it in the task sees the old world. Take
  `*context->GetWorld()` in the task.
- **Reflected enums use the default `int` underlying type.** The serializer reads 4 bytes for every enum, even one
  declared `: uint8_t`, so a narrow enum serializes padding and the REST API reports garbage or "is not a valid
  constant".
- **`add()` returns `flecs::entity`, not `flecs::component<T>`.** Chain `.member<>()` first and `.add(...)` last.
- **Tag queries match every entity carrying the tag**, systems included. Filter on the identity data too
  (`.with<SceneTag>().with<Data>()`).
- **Finding an engine system by name.** Systems registered in a module constructor live under the module's scope, so a
  bare `lookup("Name")` misses them. Iterate `world.query_builder().with(flecs::System).build()` and compare
  `e.name()` (guard a null name). Toggle with `system.disable()` / `.enable()`.
- **Comparing an entity name.** `e.name()` is a `flecs::string_view` with no `==` against `std::string`; compare
  `std::string_view{e.name().c_str()} == name`.
- **Naming a child.** `world.entity("lamp").child_of(owner)` looks the name up in the root scope, so a second owner's
  `"lamp"` resolves to the first one's entity. Create, parent, then name:
  `world.entity().child_of(owner).set_name("lamp")`.
- **Adding components inside a query's `each`** (outside a system) moves the entity's table mid-iteration. Collect the
  matches first, then mutate.
