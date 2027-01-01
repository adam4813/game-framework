# Save Module

JSON state save/load for the engine. A **schema-driven** system: the developer declares exactly which properties are
persisted and how each maps to and from ECS data. It is deliberately **not** a raw component dump — nothing is saved
unless it is registered.

It also keeps that string somewhere: the `save::` slot functions write named slots through the world's save backend
(a file per slot on desktop, a `localStorage` entry on the web, nowhere in a headless world). See "Save slots".

## Structure

| File                   | Purpose                                                                   |
|------------------------|---------------------------------------------------------------------------|
| `save_components.hpp`  | Plain-data holders for the schema (`SaveField`, `EntitySaveType`, …).     |
| `save_registry.hpp`    | `SaveRegistry` singleton + fluent builders + `SaveToJson`/`LoadFromJson`. |
| `save_registry.cpp`    | Serialization logic (dotted-path get/set, entity rebuild).                |
| `save_module.hpp/.cpp` | Flecs module — registers the `SaveRegistry` and the save backend.         |
| `save_backend.hpp/.cpp` | `ISaveBackend` (itself the null adapter), `SaveBackendSingleton`, `SetBackend`, `IsValidSaveName`. |
| `save_slots.hpp/.cpp`  | `save::Write/Read/Has/Delete/List(world, ...)`, the slot functions games call. |
| `file/`                | `FileSaveStore`: a file per slot, written atomically (desktop, or a test's temporary directory). |
| `local_storage/`       | `LocalStorageSaveStore`: a browser `localStorage` entry per slot (the web build). |
| `save.hpp`             | Public umbrella header (the adapters are included on their own).          |

## Two ways to bind (they mirror each other)

* **Member-pointer sugar** — type-checked, auto bidirectional via `nlohmann_json`.
* **Lambda escape hatch** — for computed / cross-component values.

Member types must be JSON-convertible (arithmetic, `bool`, `std::string`, containers, or a type with `nlohmann`
`to_json`/`from_json`). For anything else, use the lambda escape hatch.

## Usage

Register the schema once (typically during scene/module setup):

```cpp
auto& save = world.get_mut<engine::save::SaveRegistry>();

// Singleton component members -> nested JSON under "economy".
save.Singleton<Economy>("economy")
    .Member("tokens", &Economy::parlorTokens)
    .Member("points", &Economy::scorePoints);

// Computed / cross-component value via the lambda escape hatch.
save.Field("meta.playtimeSeconds")
    .Get([](const flecs::world& w) -> engine::save::Json { return w.get<RunClock>().seconds; })
    .Set([](flecs::world& w, const engine::save::Json& j) { w.get_mut<RunClock>().seconds = j; });
```

Save / load explicitly (e.g. from a menu action), keeping the text in a slot:

```cpp
if (!engine::save::Write(world, "slot1", engine::save::SaveToString(world))) {
    // tell the player: the disk or the browser's storage is full
}
engine::save::LoadFromString(world, engine::save::Read(world, "slot1"));
```

## Adding tag-based entities to a save

Mark the entities you want persisted with a tag of your choosing, then register the tag's shape. Entities are
**ephemeral**: on load, all currently tagged entities are destroyed and recreated from the saved array (no stable ids /
matching).

```cpp
struct Persist {};                          // your save tag (a zero-size struct)

// Mark instances to persist (explicit, developer's choice):
world.entity().add<Persist>().set<Upgrade>({.level = 2});

// Describe how a persisted entity serializes:
save.Entities<Persist>("upgrades")
    .Member("level", &Upgrade::level)       // pick specific members, or
    .Component<Upgrade>("upgrade");         // whole component (needs nlohmann to_json/from_json)

// Escape hatch for full control:
save.Entities<Persist>("fx")
    .Serialize([](flecs::entity e) -> engine::save::Json { return {{"kind", "spark"}}; })
    .Deserialize([](flecs::entity e, const engine::save::Json& j) { /* rebuild from j */ });
```

## Registered systems

None. Saving/loading is invoked explicitly by game code via `SaveToJson` / `LoadFromJson`
(or the `*String` convenience wrappers). The module registers the `SaveRegistry` singleton, and installs the null save
backend when none was set before import.

## Worked example

`games/sandbox/src/game/meta_save_example.{hpp,cpp}` wires this module into game state end-to-end:

* Singleton member binding for `MetaProgress` (tokens / score / runs).
* Tag-based ephemeral entities for permanent unlocks (`PersistTag` + `UnlockedUpgrade`).
* Slot-based persistence through the **save slot functions** (`save::Write`/`Read`/`Has`/`Delete`/`List`) — a
  file per slot on desktop, a `localStorage` entry on the web.
* Script-facing verbs (`SaveGame(name)`, `LoadGame(name)`, `AddParlorTokens`, `UnlockUpgrade`, …) exposed via
  `RegisterGlobalFunctionForScripts` beside the engine's `DeleteSave` and the other slot globals, driven by
  `games/sandbox/assets/scripts/save_demo.as`.
* A demonstrative save-management UI (`games/sandbox/src/game/save_ui.{hpp,cpp}`): a **New Save** button plus a scrollable list of
  slots, each with **Load** and **Delete**, rebuilt live as slots change.

Run the Game scene: use the save panel (top-left) to create / load / delete named slots, or press
`1`/`2`/`3` to change progress, `F5` to quicksave, `F9` to reload.

## Save slots

The schema turns the world into JSON; the slot functions keep that JSON under a name, through the world's save
backend, a key-value blob store:

```cpp
engine::save::Write(world, "slot1", engine::save::SaveToString(world));
if (engine::save::Has(world, "slot1")) {
    engine::save::LoadFromString(world, engine::save::Read(world, "slot1"));
}
for (const std::string& name : engine::save::List(world)) { /* sorted */ }
engine::save::Delete(world, "slot1");
```

A slot name must not be empty or hold `/`, `\` or `..`: an invalid name writes nothing and reads as missing, and a
backend never sees one. `Read` returns `""` for a missing slot.

Scripts reach the same slots through `WriteSave`, `ReadSave`, `HasSave`, `DeleteSave` and `ListSaves`
(`docs/script-api-reference.md`, "Save"), which the module registers.

### Backends

`SaveBackendSingleton` owns the world's `ISaveBackend`. Its base class is the null adapter (writes dropped, every slot
missing), installed by the module when nothing was set before import, so a headless world (a server, a tool, a test)
saves nowhere with no setup. A world without the save module behaves the same. `RunApp` and `RunHeadless` set the build's adapter
before the game's setup runs:

| Adapter | Where | Slots |
|---------|-------|-------|
| `FileSaveStore` (`file/`) | desktop | `<directory>/<name>.json`; RunApp uses `DefaultSaveDirectory()`, `saves/` beside the executable |
| `LocalStorageSaveStore` (`local_storage/`) | web | `localStorage` key `game_save_<name>`; survives a page reload |

`FileSaveStore` creates its directory on the first write. A write is atomic and durable: the data goes to
`<name>.json.tmp`, is flushed to the disk (`_commit` on Windows, `fsync` elsewhere, which also flushes the directory
after the rename), and is then renamed over the slot, so a crash or power loss mid-write leaves the previous save
intact. A leftover `.tmp` file isn't a slot; the next write to that slot replaces it. The `localStorage` write is a
single `setItem`, atomic in the browser with no durability promise beyond what the browser gives.

A test, or a dedicated server, picks its own directory with `SetBackend`, before or after importing the module:

```cpp
engine::save::SetBackend(world, std::make_unique<engine::save::FileSaveStore>(tempDir));
world.import<engine::save::SaveModule>();
```
