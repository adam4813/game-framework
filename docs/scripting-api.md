# Scripting API

Backend-agnostic ECS scripting. Scripts run as **child entities** of a host and interact with the world through a
reflection-driven API. The active backend (AngelScript today) is chosen at startup and imported first so every other
module can expose its components to scripts from its constructor.

Deep dives: [scripting/README.md](../src/engine/scripting/README.md) (the API contract) and
[angelscript/README.md](../src/engine/scripting/angelscript/README.md) (backend internals, WASM constraints).

## Attaching a script

Scripts attach as a child of the host, one `ScriptComponent` per child (multiple scripts per host = multiple children).
`source_path` and `inline_source` are mutually exclusive.

```cpp
auto s = world.entity("FooScript").child_of(host);
s.set<engine::scripting::ScriptComponent>({ .source_path = "scripts/foo.as" });
```

The backend's `ScriptComponent.OnSet` observer compiles/instantiates the script; `OnRemove` tears it down. In scripts,
`self` is the **host entity**: the script is the `ScriptComponent`, and the child that carries it holds nothing else, so
`self.GetTransform()` reads the host's `Transform` and `self.GetParent()` is the host's parent.

## Component access API

Every component registered with `RegisterComponentForScripts(world, world.component<T>())` gains four entity methods in
scripts. The exact signature depends on whether the entity reference is mutable or const:

**On a mutable Entity&:**

| Method            | Returns        | Behaviour                                                                     |
|-------------------|----------------|-------------------------------------------------------------------------------|
| `T@ GetT()`       | mutable handle | Direct pointer into ECS storage; **does not mark component modified**.        |
| `T@ MutT()`       | mutable handle | Direct pointer into ECS storage; **marks the component modified** every call. |
| `T@ AddT()`       | mutable handle | Ensures the component exists (adds zero-initialised if absent).               |
| `void SetT(T@ v)` | —              | Upsert: add if absent, replace value if present.                              |

**On a const Entity&:**

| Method                  | Returns      | Behaviour                           |
|-------------------------|--------------|-------------------------------------|
| `const T@ GetT() const` | const handle | Read-only pointer into ECS storage. |

### When to use each method:

**`GetT()`** — Safe mutable access without notifications. Use for private mutations or reads where observer
notifications would be unwanted:

```angelscript
// Read and modify without observer side effects
SoundEffect@ sfx = self.GetSoundEffect();  // no modified() call
sfx.path = "sfx/land.wav";                  // change is local to this frame
sfx.Fire();                                 // only this explicit call has side effects
```

**`MutT()`** — Notify Flecs that you modified a component. Use when you want `OnSet` observers to fire immediately:

```angelscript
SoundEffect@ sfx = self.MutSoundEffect();  // calls modified() internally
sfx.path = "sfx/land.wav";                  // OnSet re-fires → new handle resolved, observers run
sfx.Fire();                                 // playing = true; SoundEffectPlayback picks it up
```

**`GetT() const`** — Read-only on a const entity. Compile error if you try to modify:

```angelscript
const SoundEffect@ sfx = self.GetSoundEffect();  // const reference (if self is const)
// sfx.path = "..."; // compile error: cannot modify
Print("Sound: " + sfx.path); // OK
```

**Performance note:** `MutT()` marks the component modified even on read-only access. In hot read paths, prefer
`GetT()` (on a mutable entity) or the copy-returning singleton getters.

### ScriptTraversal — transparent relationship navigation

Some components (e.g., `Material`) may live on a child entity linked via a relationship (e.g.,
a material entity linked to the renderable via `RenderWith`). The **ScriptTraversal** pattern lets scripts access these
transparently without knowing the relationship structure:

```angelscript
Material@ mat = self.GetMaterial();     // If not found on host, the scripting backend navigates
                                         // through (ScriptTraversal, RenderWith) to find it
string albedo = self.GetAlbedo();       // an Asset Role of the material: found on the same entity
```

The backend registers the traversal relationship at component registration time; scripts never explicitly navigate
relationships.

### Asset Roles: what an entity draws, plays or writes with

An Asset Role (its mesh, albedo, sound, font) is a relationship pair, not a component, so it has its own methods on
`Entity`, named after the role:

```angelscript
string path = self.GetAlbedo();      // the Asset's path; "" for none or a runtime Asset
self.SetAlbedo("textures/x.png");    // the Asset for a path, as the level loader resolves it
self.SetAlbedo("");                  // none
self.SetAlbedo(image);               // a runtime Asset the script made
```

A material's roles (`Albedo`, `NormalMap`, `OrmMap`, `EmissiveMap`, `SurfaceShader`) act on the entity the renderer draws
the material from: the entity itself when it has its own `Material`, else its `RenderWith` target, else its parent's.
**Setting one on a shared material changes every entity that draws with it**; give the entity its own `Material` first to
change it alone (`self.AddMaterial()`, in `OnInit`, `PreTick` or `Tick`: in `PostTick` and callbacks the new `Material`
only counts from the next frame).
The other roles (`Mesh`, `AnimationSet`, `Sound`, `MusicTrack`, `Font`, the UI textures) act on the entity itself.

A setter can add or remove a pair, which moves the entity in storage as `AddT()` does, so fetch component handles after
it: one from before (`Material@ m = self.GetMaterial(); self.SetAlbedo(p); m.color = ...`) points at the old place.

In C++, `assets::RegisterAssetRoleForScripts<Role>(world, "Name")` is all a new role needs. It loads paths with the
role's `kLoad`; a role held on another entity passes the function that finds it
(`RegisterAssetRoleForScripts<Albedo, MaterialSourceOf>(world, "Albedo")`).

### Runtime Assets: images and meshes a script makes

A script holds a runtime Asset as an `Entity`:

```angelscript
Entity g_image;

void OnInit(Entity self) {
    array<Rgba> pixels(8 * 8, Rgba(255, 255, 255, 255));
    g_image = self.CreateImage(8, 8, pixels); // self owns it
    self.SetAlbedo(g_image);
}

void Repaint(array<Rgba>@ pixels) { g_image.UpdateImage(pixels); } // same size
```

- **The entity it was made on owns it.** Destroying that entity destroys its runtime Assets, so a script needs no
  cleanup in `OnDestroy`. `asset.DestroyAsset()` destroys one sooner, such as before making its replacement. Removing
  or replacing only the script leaves them.
- **Destroying one removes it from every entity using it**, the owner or not.
- **A wrong size makes or changes nothing** and logs a warning; `CreateImage` and `CreateMesh` then return a null
  `Entity` (`GetId() == 0`).
- **In `PostTick` and callbacks**, which run deferred, a new Asset can be given to a role at once, but takes
  `UpdateImage` and the mesh writes only from the next frame.

See [script-api-reference.md](script-api-reference.md), "Runtime Assets", for every method.

**Relationship access in scripts:** Direct access to arbitrary relationships (e.g., getting the `LookAt` target of a
camera) is not yet exposed to scripts. Workarounds:

1. Store the relationship target as a component field if the relationship is static (e.g., store the target entity ID).
2. Use `ScriptTraversal` if the relationship is used only for component navigation (the `RenderWith` pattern above).
3. Extend the scripting backend to expose relationship getters (future work).

## Singletons

Registered with `RegisterSingletonForScripts`, exposed as global getters that return a **copy** (the type's defaults when
the world has none):

```angelscript
InputState input = GetInputState();
bool jump = input.WasKeyPressed(Key_Space);
```

One registered with `SingletonAccess::ReadWrite` has a global setter too. Change the copy, then set it:

```angelscript
PostProcess post = GetPostProcess();
post.exposure = 1.0f + 0.5f * sin(time);
SetPostProcess(post);
```

## Key codes

Always use the `Key_<Name>` script globals (which map to `engine::input::KeyCode`) — never raw integers or backend key
codes:

```angelscript
if (input.WasKeyPressed(Key_Space))  { /* jump   */ }
if (input.WasKeyPressed(Key_Escape)) { /* pause  */ }
```

## Script lifecycle

All entry points are optional; implement any subset:

| Function                          | Phase                           | Use                                   |
|-----------------------------------|---------------------------------|---------------------------------------|
| `OnInit(Entity self)`             | First `PreUpdate` tick          | One-time setup, cache initial values. |
| `PreTick(Entity self, float dt)`  | `PreUpdate` (`ScriptPreTick`)   | Input pre-processing.                 |
| `Tick(Entity self, float dt)`     | `OnUpdate` (`ScriptOnTick`)     | Main game logic.                      |
| `PostTick(Entity self, float dt)` | `PostUpdate` (`ScriptPostTick`) | Reacting to the frame's changes.      |
| `OnDestroy(Entity self)`          | On `ScriptComponent` remove     | Teardown.                             |

The three tick systems carry `ecs::Pausable`, so script logic halts while the game is paused. They map to
`ScriptTickPhase::Pre/On/Post`. `OnInit`, `PreTick` and `Tick` run undeferred, so their changes apply at once;
`PostTick` runs deferred, so its changes apply at the next merge.

A script whose entry point throws is logged with the line and disabled: `ScriptComponent.error` becomes `RuntimeError`
and none of its entry points, `OnDestroy` included, runs again. A callback the script bound (a `SetOnClick` handler) that
throws is only logged, and the callback stays bound.

## Extending the API from C++

All helpers but the `assets::` one (`assets/asset_role_scripts.hpp`) live in `scripting_module.hpp`. They no-op safely if
the backend singleton is absent (`world.has<ScriptBackendSingleton>()` guard). Register once, after the backend is
imported.

| Helper                                                                 | Exposes                                           |
|------------------------------------------------------------------------|---------------------------------------------------|
| `RegisterValueTypeForScripts(world, typeEntity)`                       | A Flecs-meta value type (`vec2`, `vec3`, `Rgba`). |
| `RegisterComponentForScripts(world, componentEntity)`                  | `GetT`/`AddT`/`SetT` for a component.             |
| `RegisterSingletonForScripts(world, componentEntity)`                  | A global `T GetT()` copy getter; `SetT` too with `SingletonAccess::ReadWrite`. |
| `RegisterComponentMethodForScripts<&C::M>(world, "M")`                 | A component method via a generated thunk.         |
| `RegisterEntityMethodForScripts(world, sig, thunk)`                    | A method on `Entity`.                             |
| `assets::RegisterAssetRoleForScripts<Role>(world, "Name")`             | `GetName`/`SetName` on `Entity` for an Asset Role. |
| `RegisterGlobalFunctionForScripts(world, sig, thunk)`                  | A free global function.                           |
| `RegisterObjectConstructorForScripts(world, type, params, ctor, dtor)` | A non-default ctor on a value type.               |
| `RegisterGlobalConstantsForScripts(world, {...})`                      | Named global constants (`Key_*`, `Vec3_Up`, …).   |

**Script method naming convention:**

- **Getters/setters:** `GetT()`, `SetT(v)`, `AddT()` for components.
- **Callback wiring:** `Set<FieldName>(@function)` to store a callback in a `std::function` field, then invoke it with
  `<FieldName>(args)`. AngelScript property setters cannot accept `funcdef` handles, so the `Set<Name>` method is
  required instead of `field = value` syntax. (Example: `button.SetOnClick(@MyHandler)` stores the script function, then
  `button.OnClick(self)` invokes it.) See each module's README for its specific callback names and signatures.

Example (from `audio_module.cpp`) — a global function marshalled via `IScriptCallContext`:

```cpp
scripting::RegisterGlobalFunctionForScripts(world,
    {.name = "PlaySoundHandle", .return_type = ScriptValueType::MakeVoid(),
     .params = {{.type = ScriptValueType::MakeInt(), .by_reference = false, .name = "handle"}}},
    [](const IScriptCallContext& ctx, const flecs::world& w) { PlaySound(w, ctx.GetArgInt(0)); });
```

## Backend notes (AngelScript)

- **`asCALL_GENERIC` everywhere** — native calling conventions are unsupported on WASM, so every method and global is
  registered generically; the same code runs on desktop and browser.
- Components are `asOBJ_REF | asOBJ_NOCOUNT` (handles into Flecs storage, no ref-counting, no factory — use `AddT()`);
  math primitives stay `asOBJ_VALUE | asOBJ_POD`.
- Members are exposed by offset from the same Flecs meta metadata, so any reflected member — including `std::string`
  (registered as the opaque `"string"` type) — is script-accessible.
- `AddT()` in deferred mode returns a pointer into the command buffer; the write is applied on flush (the standard Flecs
  pattern for adding components from a system).

For the complete catalogue of exposed script types, globals, and component methods per module, see
[script-api-reference.md](script-api-reference.md).
