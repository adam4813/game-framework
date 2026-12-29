# AngelScript Backend

Implementation of `IScriptBackend` for AngelScript 2. Translates the engine's reflection-driven component API into
AngelScript type registrations and generic-calling-convention dispatchers.

## Why generic calling convention everywhere

AngelScript's native calling conventions (`asCALL_THISCALL`, `asCALL_CDECL`) are unsupported on WebAssembly. Every
method and global function is registered via `asCALL_GENERIC` so the build works identically on desktop and WASM.

## Add-ons

The vcpkg `addons` feature installs every AngelScript add-on as source. The engine compiles and registers only the
add-ons a binding needs: each one goes in `as_addons.cpp` (compiled) and `AngelScriptBackend` (registered) in the
change that first uses it, with a script test exercising it. `as_addons.cpp` is the list of what scripts have:
`scriptstdstring` (`string`), `scriptarray` (registered as the default array, so `T[]` works; it backs
`ScriptValueType::MakeArray` returns such as `RaycastAll`, tested in `tests/unit/raycast_script_test.cpp`) and
`scriptmath` (`sin`, `sqrt`, `abs` and the rest, listed in `docs/script-api-reference.md`, "Math functions").

Scripts are level content, so registration is a sandbox decision: `scriptfile` and `scriptsocket` would give any
level's script disk and network access (and sockets don't exist on WASM), and `contextmgr` changes how scripts
execute rather than adding types. Each of those needs its own design decision before it's registered.

## Component type registration

Components registered via `RegisterComponentForScripts` are registered as
`asOBJ_REF | asOBJ_NOCOUNT` reference types (not `asOBJ_VALUE | asOBJ_POD`):

- **Ref type** (`asOBJ_NOCOUNT`) — scripts hold a handle (`T@`) pointing directly into Flecs component storage. No
  ref-counting; Flecs owns the lifetime.
- **No factory** — scripts cannot construct a new instance with `T()`. Use `AddT()` on an entity instead.
- **Members exposed by offset** via `RegisterObjectProperty` — the same Flecs-reflected member metadata drives this, so
  any type registered in Flecs meta (including the opaque `string`
  type) is accessible from scripts.

Value types (math primitives: `vec2`, `vec3`, `Rgba`) stay `asOBJ_VALUE | asOBJ_POD` and are registered via
`RegisterValueTypeForScripts`. `Entity` (`ScriptEntityRef`) is reflected as an opaque type serialized as its entity, so
a reflected value type can hold one as a field (`RaycastHit.entity`, `RaycastFilter.ignore`).

## Component access variants: `GetT()`, `MutT()`, and const access

Three variants are registered for each component:

- **`GetT()`** (`ComponentGetRefGeneric`) — mutable handle without marking modified. Use for read-only or silent mutations.
- **`MutT()`** (`ComponentGetMutRefGeneric`) — mutable handle that calls `host.modified(component_id)`, firing `OnSet` observers.
- **`GetT() const`** (`ComponentGetConstRefGeneric`) — const handle, only on const entity references. Read-only only.

## `AddT()` and queued structural changes

`ComponentAddGeneric` calls `ecs_ensure_id`, which adds the component (zero-initialized) if absent. In `OnInit`,
`PreTick` and `Tick` the script has the real world, so the add applies at once. In `PostTick` and callbacks it has a
stage: the add is queued and a pointer to temporary command storage is returned. Scripts write to this pointer, and
Flecs applies the value at the merge.

## String member support

`std::string` is registered as an opaque Flecs type named `"string"` (matching the AngelScript
`scriptstdstring` registration). `ResolveMemberTypeName` maps the Flecs `std::string` entity to
`"string"` via the generic name lookup, so string members on components (e.g. `AnimationPlayer.clip`) are automatically exposed as `string` properties via `RegisterObjectProperty`.

Mutations through these properties go directly to the ECS storage. Use `MutT()` when you need observer notifications, or `GetT()` for silent mutations.
