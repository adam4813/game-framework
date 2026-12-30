# Scripting System

Backend-agnostic ECS scripting layer. A script is a `ScriptComponent` on a child entity of its host and interacts with
the ECS world through a reflection-driven API. The active backend (currently AngelScript) is chosen at startup; see
`angelscript/` for implementation notes.

## Script lifecycle

A script defines any of these entry points; each one it leaves out is skipped.

| Function                          | Phase                   | Typical use                            |
|-----------------------------------|-------------------------|----------------------------------------|
| `OnInit(Entity self)`             | First PreUpdate tick    | One-time setup, caching initial values |
| `PreTick(Entity self, float dt)`  | Per-frame, before main  | Input pre-processing                   |
| `Tick(Entity self, float dt)`     | Per-frame, main         | Game logic                             |
| `PostTick(Entity self, float dt)` | Per-frame, after main   | Reacting to the frame's changes        |
| `OnDestroy(Entity self)`          | ScriptComponent removed | Teardown                               |

`self` is the **host entity**. The script is the `ScriptComponent`; the child entity that carries it holds nothing else,
so `self` is the entity whose components the script reads and writes (`self.GetTransform()`), and `self.GetParent()` is
the host's parent.

`OnInit`, `PreTick` and `Tick` run immediately: a component a script adds or sets there exists at once. `PostTick` is
the reactive phase and runs deferred, so what a script changes there applies at the next merge.

A script whose entry point throws (a null handle dereferenced, an array index out of range) is logged with the line and
disabled: its `ScriptComponent.error` becomes `RuntimeError` and no entry point, `OnDestroy` included, runs again. A
callback the script bound (a `SetOnClick` handler) that throws is only logged, and the callback stays bound.

Setting a `ScriptComponent` again (`set`, or `get_mut` + `modified`) replaces its script: the old instance gets
`OnDestroy` (unless it had failed) and is destroyed, so the callbacks it bound stop firing, then the new script starts
from `OnInit` with `error` cleared. Copying a `ScriptComponent` (a clone) never copies the instance: the copy compiles
its own.

## Component access API

Every ECS component registered with `RegisterComponentForScripts` exposes four entity methods. The exact signature
depends on whether the entity reference is mutable or const:

**On a mutable Entity&:**

| Method            | Returns        | Marks Modified?  | Behaviour                                                              |
|-------------------|----------------|------------------|------------------------------------------------------------------------|
| `T@ GetT()`       | mutable handle | No               | Direct pointer into ECS storage; allows mutation but no notifications  |
| `T@ MutT()`       | mutable handle | Yes (every call) | Direct pointer into ECS storage; marks component modified on each call |
| `T@ AddT()`       | mutable handle | —                | Ensures the component exists (adds with defaults if absent)            |
| `void SetT(T@ v)` | —              | —                | Upsert: adds the component if absent, replaces value if present        |

**On a const Entity&:**

| Method            | Returns      | Behaviour                                              |
|-------------------|--------------|--------------------------------------------------------|
| `const T@ GetT()` | const handle | Read-only pointer into ECS storage; cannot be modified |

### `GetT()` — mutable access without notifications (mutable entity only)

`GetT()` on a mutable entity reference returns a mutable handle but does **not** mark the component modified. You can
read and modify fields, but `OnSet` observers will not fire. Use this when you need to mutate privately or read state
without triggering side effects:

```angelscript
// Read or modify without triggering OnSet observers
SoundEffect@ sfx = self.GetSoundEffect();
sfx.path = "sfx/land.wav"; // modified, but observer does NOT fire — load happens on next MutT() or SetT()
Print("Path was: " + sfx.path); // you can read what you just wrote
```

### `GetT()` — read-only access (const entity only)

`GetT() const` on a const entity reference returns a const handle for pure reads. Use this when you want to ensure
the component is not accidentally modified:

```angelscript
// Pure read — compile error if you try to modify
const Entity& host = GetHost(); // hypothetically const
const SoundEffect@ sfx = host.GetSoundEffect(); // const reference
Print("Sound: " + sfx.path); // OK
// sfx.path = "..."; // error: cannot modify const handle
```

### `MutT()` — in-place mutation with notifications

`MutT()` returns a mutable handle and marks the component modified on every call. Use this when you need `OnSet`
observers to fire; typical use is making changes and having them immediately processed by observers:

```angelscript
// In-place mutation — MutT() marks modified, so OnSet observers fire immediately
SoundEffect@ sfx = self.MutSoundEffect();
sfx.path = "sfx/land.wav"; // observer re-triggers, new sound loaded automatically
sfx.Fire();                 // playing = true, SoundEffectPlayback picks it up this frame
```

**Performance note**: `MutT()` dirties the component every time it's called, regardless of whether you actually write
to it. In hot read-only paths, use `GetT()` or the generic field accessors (`GetFloat`, `GetInt`, `GetBool`) instead.

### `AddT()` — ensure component exists

`AddT()` ensures the component is present (zero-initialized if just added). Useful for guaranteeing a component before
mutation without knowing whether it already exists:

```angelscript
// Guarantee Timer exists, then start it
Timer@ t = self.AddTimer();
t.duration = 5.0f;
t.remaining = 5.0f;
```

### `SetT()` — upsert

`SetT(v)` copies a value into ECS storage, adding the component if it isn't present yet. Use it when you have a
standalone value to push onto an entity rather than fetching and mutating:

```angelscript
// Upsert: copies the value from one entity's SoundEffect onto another
SoundEffect@ src = otherEntity.GetSoundEffect();
self.SetSoundEffect(src);
```

## Key codes

Always use `engine::input::KeyCode` constants via the `Key_<Name>` script globals — **never raw integers or
backend-specific key codes**:

```angelscript
if (input.WasKeyPressed(Key_Space))  { /* jump   */ }
if (input.WasKeyPressed(Key_T))      { /* toggle */ }
if (input.WasKeyPressed(Key_Escape)) { /* pause  */ }
```

See `engine/input/input_components.hpp` for the full `KeyCode` list.

## Singleton access

Singletons registered with `RegisterSingletonForScripts` are exposed as global getter functions that return a **copy**
of the singleton value:

```angelscript
InputState input = GetInputState();
bool jump = input.WasKeyPressed(Key_Space);
```

## Arrays

The AngelScript backend registers the `scriptarray` add-on as the default array, so `T[]` and `array<T>` both work, for
script-built arrays and for arrays the engine returns. A global function returns one by declaring
`ScriptValueType::MakeArray(element_type)` as its return type and calling `ctx.SetReturnArray(element_type, data,
count)` in its thunk; the element type must be a registered value type. An array of strings declares
`ScriptValueType::MakeStringArray()` and calls `ctx.SetReturnStringArray(values)` (the save module's `ListSaves`). The
physics queries do the first:

```angelscript
RaycastHit[]@ hits = RaycastAll(origin, direction, 50.0f, RaycastFilter());
for (uint i = 0; i < hits.length(); ++i) { Print(hits[i].entity.GetName()); }
```

A parameter takes an array too: `ScriptValueType::MakeArray(element_type)` (`flecs::I32` for ints) declares
`const array<T> &in`, and the thunk copies it out with `ReadScriptArray<T>(ctx, index)`.

## Asset Roles and Entity methods

`assets/asset_role_scripts.hpp` gives an Asset Role its `Get<Name>()` / `Set<Name>(...)` methods on `Entity` in one
call, `assets::RegisterAssetRoleForScripts<Role>(world, "Name")`; pass the function that finds the role's holder when that isn't the
entity itself (`docs/scripting-api.md`, "Asset Roles"). Any other method on `Entity` goes through
`RegisterEntityMethodForScripts(world, sig, thunk)`, whose thunk reads its entity with `ScriptReceiver(ctx)`.

## Physics queries

`Raycast` and `RaycastAll` cast rays from scripts; `RaycastHit` and `RaycastFilter` are value types and `Layer_*`
constants build a layer mask. See `docs/script-api-reference.md` ("Raycasts").

## Script-assignable callbacks

Two backend primitives let scripts supply callbacks; both wrap the script function in a
reference-counted `IScriptFunctionHandle` that C++ invokes later (typically via a `std::function`).
Callback signatures are **entity-first** — script funcdefs have no implicit receiver, so the subject
entity is passed explicitly as the first parameter.

### Callback as an argument — `RegisterCallbackFunctionForScripts`

Declares `void <name>(<fixed args...>, <funcdef>@)` — the trailing argument is the callback. The
sink receives the fixed arguments and a `IScriptFunctionHandle`, and stores/uses it however it likes.
Used for per-entity handlers backed by existing component storage, e.g. the UI module's button click:

```cpp
scripting::RegisterCallbackFunctionForScripts(world,
    { .name = "SetOnClick",
      .fixed_params = {{ .type = MakeObject(world.component<ScriptEntityRef>()), .name = "button" }},
      .callback = { .funcdef_name = "ClickCallback",
                    .params = {{ .type = MakeObject(world.component<ScriptEntityRef>()), .name = "button" }} } },
    [](IScriptCallContext& ctx, flecs::world&, IScriptFunctionHandle* handle) {
        auto* ref = static_cast<ScriptEntityRef*>(ctx.GetArgObject(0));
        if (!ref || !handle) return;                 // null handle clears
        handle->AddRef();
        auto sp = std::shared_ptr<IScriptFunctionHandle>(handle, [](auto* h){ if (h) h->Release(); });
        ref->GetEntity().set<OnClick>({[sp](flecs::entity e){
            ScriptEntityRef r{e}; const void* a[] = {&r}; sp->Invoke(e.world(), a, 1);
        }});
    });
```

```angelscript
// script on a button: bind self (the button) to a handler
SetOnClick(self, @OnClicked);
void OnClicked(Entity button) { Print("clicked " + button.GetName()); }
```

### Callback on a descriptor view — `RegisterCallbackViewTypeForScripts`

Exposes a C++ struct as a **non-owning reference view** (`asOBJ_REF | asOBJ_NOCOUNT`) with plain
fields by offset plus callback slots. Each slot registers a setter method `view.Set<Name>(@fn)` and
an optional invoker `view.<Name>(<params>)`. The setter's sink stores the callback on the C++ object (no separate proxy
struct or funcdef-handle field); the invoker fires the stored callback — which may
be script- or C++-registered. The tilemap module uses this for `TileDescriptor.SetOnEnter` /
`TileDescriptor.OnEnter` (see `engine/tilemap/README.md`).

> **AngelScript property syntax (`view.name = @fn`) is not usable for callbacks.** Property setters
> coerce their value parameter to `const T &in`, which is invalid for a funcdef handle. A
> `Set<Name>(@fn)` method is the portable form; funcdef handles work fine as normal method arguments.

### IScriptFunctionHandle lifetime

`IScriptFunctionHandle` is reference-counted (initial count 1). The backend releases its own reference
after the sink returns, so a sink that retains the callback must `AddRef()` it (typically by wrapping
it in a `shared_ptr` with a `Release` deleter, as above). `Invoke(world, args, count)` runs the
callback in the caller's `world` (see "The calling world") and marshals each `args[i]` (a pointer to the C++ value) to
the matching AngelScript type from the registered parameter list.

### Safe shutdown requirements

**Important**: always pass funcdef handles with `@` to avoid implicit delegate creation:

```angelscript
td.SetOnEnter(@OnPromptTileEnter);   // ✓ direct function handle
// td.SetOnEnter(OnPromptTileEnter);  // ✗ creates an implicit delegate (GC-tracked, harder to clean up)
```

## The calling world

Every entry into a script takes a world: `OnInit`, `Tick`, `OnDestroy`, `CallFunction` and `Invoke`. `self` and the world
handed to a `GlobalFunctionThunk` or `ScriptCallbackSink` are that world: the stage of the system ticking the script or
firing its event, or the world itself outside a system. A thunk reads and changes the world through that argument, never
through one captured at registration, which is read-only while systems run.

## Event-driven scripts

A script with no per-frame work can skip `ScriptComponent` and react to discrete events (a Stage starts, an enemy dies,
a timer runs out) that the game fires.

### Calling a script function (`CallFunction`)

Create the instance with `IScriptBackend::CreateInstanceFromFile`, then call
`IScriptInstance::CallFunction(world, name, args)`. `args` is a `std::span<const ScriptArg>` of `int`, `float` or
`std::string`, and picks the overload whose parameters they fill (a string goes to a `const string &in` or a by-value
`string`). The result is `Ok`, `NotDefined` (no function of that name takes those arguments) or `Failed` (the script
threw; the backend logs it, and the message and line go in the optional `error`). `Functions()` lists the script's
global functions as `{name, return_kind, params}`.

### `EventHost` (`event_host.hpp`)

`EventHost` is the machinery around those calls, configured with the game's event table (`{name, params}`), its script
slots and an optional timer event:

```cpp
scripting::EventHost events{{.log_tag = "[Campaign]",
                             .events = {{"OnStageStart", {}}, {"OnKill", {String, String}}, {"OnTimer", {String}}},
                             .slots = {"act", "stage"},
                             .timer_event = "OnTimer"}};
events.Load(world, 0, "act_1", backend.CreateInstanceFromFile(path, host)); // logs a misspelled On* handler
events.Fire(world, "OnKill", args);   // each slot's handler, in slot order
events.ApplyQueue(world);             // the game commands those handlers queued
events.StepTimers(world, dt);         // After() timers that ran out fire OnTimer(name)
events.UnloadAll(world);              // before dropping the host
```

- **Handlers checked at load.** `AnalyzeHandlers(events, functions)` matches a script's functions to events by name
  and parameter kinds; an `On*` function that matches none (a typo, the wrong parameters) is logged, since it would
  never run.
- **Queued calls.** A game command registered as a global function calls `events.Queue(world, label, apply)`. It is
  accepted only while a handler is running, stamped with that script's id, and applied, in call order, when the game
  calls `ApplyQueue` at a safe point; `apply` returns a refusal reason or an empty string.
- **Timers.** A global `After(seconds, name)` calls `events.After(...)`; the timer fires `timer_event` on the script
  that set it, and is dropped if that slot is reloaded.
- **A handler that throws** is logged once and disables its own script until the slot is loaded again.

Crabnado's campaign scripts (`games/crabnado/src/campaign_script.cpp`) are the first user.
