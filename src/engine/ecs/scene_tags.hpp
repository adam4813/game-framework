#pragma once

namespace engine::ecs {

// Mode tags on a *system*: the kind of scene it runs in. A scene's pipelines leave out the other kind
// (`SceneBase::BuildPipelines`), and a system with neither runs in every scene. They say nothing about which scene is
// active: a scene's identity is its own tag (`scene::RegisterScene<Tag>`).
struct GameScene {}; // gameplay scenes, not menus
struct MenuScene {}; // menu and overlay scenes only

// On the world (`world.add<ecs::Paused>()`): the active scene is paused. The scene module swaps in the pipeline without
// the Pausable systems, and the fixed step runs no Ticks.
struct Paused {};

// On an entity that is part of the Level: placed by level::LoadLevel or by a Scene's Load(), not spawned during play.
// A game adds it to anything else it places as part of its Level. Instances of a prefab don't inherit it. Only the
// networking module registers it, so only a world that imports networking has it.
struct LevelEntity {};

} // namespace engine::ecs
