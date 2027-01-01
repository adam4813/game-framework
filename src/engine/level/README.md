# Level System (data-driven scene loading)

Builds entity trees from JSON so scene content lives in data, not hardcoded C++. Component names, relationships, and
singletons in the JSON map to loader callbacks in a registry (Strategy/Registry pattern), so adding a loadable component
is a registration — never an edit to a central `if/else`.

## Architecture: Decentralized Loaders

The `LevelModule` is now a **generic registry** that each engine subsystem populates. On import:

1. **LevelModule** imports first and creates the `LevelRegistry` singleton with only the core "transform" loader.
2. **Each engine module** (render, physics, audio, scripting, particles) registers its own component, singleton, link,
   and ref loaders in its constructor.
3. **The game layer** registers game-specific components and relationships.

```cpp
// In render_module.cpp constructor:
engine::level::RegisterComponentLoader(world, "material", [](flecs::entity e, const nlohmann::json& j) {
    e.set<assets::Material>({.color = /* ... */});
});
engine::level::RegisterLink(world, "render_with", [](flecs::entity parent, flecs::entity child) {
    parent.add<render::RenderWith>(child);
});
engine::level::RegisterRef(world, "look_at", [](flecs::entity self, flecs::entity target) {
    self.add<render::LookAt>(target);
});
```

## JSON schema

```json
{
  "singletons": {
    "environment": {"sky": [120, 150, 200, 255], "horizon": [150, 150, 150, 255], "ground": [70, 60, 50, 255], "intensity": 0.5},
    "post_process": {"exposure": 0.5}
  },
  "entities": [
    {
      "name": "Floor",
      "components": {
        "transform": {"position": [0, 0, 0], "scale": [10, 0.5, 10]},
        "cube": {"size": [1, 1, 1]},
        "rigid_body": {"motion_type": "static", "friction": 0.5},
        "collision_shape": {"type": "box", "box_half_extents": [5, 0.25, 5]}
      },
      "children": [
        {
          "link": "render_with",
          "components": {
            "material": {"color": [235, 240, 235, 255], "cast_shadow": false},
            "albedo": {"path": "textures/checker.png"}
          }
        }
      ]
    },
    {
      "name": "Camera",
      "components": {
        "transform": {"position": [0.0, 5.0, 5.0]},
        "camera": {"fov": 60.0, "aspect_ratio": 1.7777778}
      },
      "refs": {
        "look_at": "Target"
      }
    },
    {
      "name": "Target",
      "components": {
        "transform": {"position": [0, 0, 0]}
      }
    }
  ]
}
```

### Entity structure

- **`components`** — component data to load onto the entity.
- **`children`** — nested child entities.
- **`link`** (on children) — a named relationship to wire to the parent (e.g., `"render_with"` wires
  `RenderWith(parent → child)`). Resolved eagerly during entity building.
- **`refs`** (on entities) — named-entity relationships, resolved after the whole tree is built (e.g.,
  `"look_at": "Player"` wires `LookAt(self → Player)`).

Asset paths (`albedo`, `mesh`, `sound_effect`, `script`, `shader`) are resolved against the `AssetRoot`
automatically.

### Editing Assets

A top-level **`assets`** object maps an Asset's path to components, applied with the same loaders as an entity's
`components`, onto the live Asset rather than a new entity. Today that is a model's material Asset
(`<file>#material/<name>`, set up by the render module through `SetAssetFinder`), so one material of a model changes
without touching the file:

```json
"assets": {"models/robot.glb#material/Main": {"material": {"color": [90, 160, 255, 255]}}}
```

It runs after the entities are built, so the model a level entity loads is live; a path no live Asset has is logged and
skipped. On an Asset, the `material` loader keeps the fields an edit leaves out (the file's values). An Asset is shared,
so the edit shows on every entity using it, and it lasts as long as the Asset does, until its last user goes: a scene
that takes the same model up while the editing scene's entities still hold it (a switch between two levels using it)
draws the edit too, and deleting an edit takes effect once the model has been unloaded.

`transform` automatically seeds the entity's `WorldTransform` once, so authors never duplicate the values.

In a world that imports networking, every entity a level file builds gets the `ecs::LevelEntity` tag, as does what a
Scene's `Load` places (not its systems, observers, components or prefabs): it is part of the Level, not spawned during
play. Networking keeps such an entity when the Client controlling it leaves. Add the tag yourself to anything else your
code places as part of the Level. Without networking the tag doesn't exist.

## Prefabs from a file

`DefinePrefab(world, name, path)` defines a prefab at the world's root from one entity definition, the object an
`entities` entry holds, `children` included. The same loaders read it, so each build makes its own version from one file:

```cpp
engine::level::DefinePrefab(world, "Cart", "prefabs/cart.json");
world.entity().is_a(world.lookup("Cart"));
```

## Built-in component loaders

**Core**: `transform`, `blackboard` (`floats`, `bools` and `strings` maps)
**Render**: `camera`, `cube`, `sphere`, `quad`, `capsule`, `mesh`, `material`, `albedo`, `normal_map`, `orm_map`,
`emissive_map`, `shader`, `directional_light`, `point_light`, `spot_light`
**Physics**: `rigid_body`, `collision_shape`, `physics_velocity`
**Audio**: `sound_effect`, `music`
**Networking** (when imported): `replicated` (`{}`, or `{"movement": false}`; see the networking README)
**Scripting**: `script`
**Particles**: `particle_emitter`
**Tilemap**: `tilemap`, `grid_position`
**Tags**: Generic `RegisterTag<T>` for any component-like tag (e.g., `"tilemap_follow_target": {}` registers the tag on
the entity).

## Built-in singleton loaders

`collision_layers` (a list of game collision layer names to register, see the physics README), `environment` (the light
from all around, a gradient or an `.hdr` image, see the render README), `physics_world`, `post_process` (exposure, tone curve and bloom, see the render README)

The render module removes `environment`'s and `post_process`'s singletons when a scene is left, so the next level starts
from the defaults.

## Built-in link loaders

`render_with` — wires `RenderWith(parent → child)` so the parent renders with the child's material.

## Built-in ref loaders

`look_at` — wires `LookAt(self → target)` so a camera or a spot light aims at the target entity.

`use_registry` — wires `UseRegistry(consumer → provider)` so the consumer navigates to its registry-owning provider via `e.target<level::UseRegistry>()`. Use this to decouple consumers (e.g. NPCs, particles) from global component queries: instead of querying all `TileSet` entities, an NPC resolves its tilemap via `e.target<UseRegistry>().get<TileSet>()`. Applies to any registry-owning entity (TileSet on a registry entity, AssetRegistry on a cache entity, etc.).

## Usage

```cpp
world.import<engine::level::LevelModule>();  // Registers core loaders and the registry

// Add a game-specific component loader (e.g., in GameModule constructor)
engine::level::RegisterComponentLoader(world, "my_component", [](flecs::entity e, const nlohmann::json& j) {
    e.set<game::MyComponent>({ .value = j.value("value", 0) });
});

// Instantiate a level file into the world (optionally under a parent entity)
auto level_root = engine::level::LoadLevel(world, "levels/demo.level.json");
// or:
auto under_scene = engine::level::LoadLevel(world, path, parent_entity);
```

## Registered systems

None — this is a data/service module. It only owns the `LevelRegistry` singleton; all access is through the free
functions above.
