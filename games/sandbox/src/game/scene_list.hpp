#pragma once

#include <functional>
#include <string>
#include <vector>

#include <flecs.h>

#include "engine/engine.hpp"

namespace game {

// One row of the title scene's list.
struct SceneListEntry {
	std::string name;                                  // the row's label; unique, and the source of its button's name
	std::function<void(const flecs::world&)> activate; // called with the stage of the system that saw the click
	std::string description;                           // optional line shown under the list while the row is selected
};

// Singleton: the scenes the title scene lists, in registration order. Add to it with AddToSceneList.
struct SceneList {
	std::vector<SceneListEntry> entries;
};

// On the list's ScrollRect entity: the row the keys act on, an index into SceneList::entries.
struct SceneListSelection {
	int row{0};
	int held_step{0};      // the direction "list_move" was held last Frame: -1, 0 or 1
	float repeat_in{0.0F}; // seconds until a held direction moves the selection again
};

// Registers the types above. Call once, before any AddToSceneList.
void RegisterSceneList(const flecs::world& world);

// Adds a row for a scene; the title scene shows it the next time it loads. An entry whose button name is empty or
// already taken is logged and dropped.
void AddToSceneList(const flecs::world& world, SceneListEntry entry);

// The entity name of an entry's button: the letters and digits of `name`, then "Button" ("Play Cube" is
// "PlayCubeButton").
std::string SceneListButtonName(const std::string& name);

// Builds the list under `parent`: a ScrollRect named "SceneList" filling `rect`, holding a Stack named "Rows" with one
// ui::Button per entry, and the selected row's description below it. The first row starts selected.
void BuildSceneList(const flecs::world& world, flecs::entity parent, engine::core::Rect rect);

// Moves the selection with the "list_move" Action, repeating while it is held and scrolling the row into view, and
// clicks the selected row on "list_open". Does nothing while a modal is open or a text field has focus. `parent` is the one given to BuildSceneList.
void HandleSceneListInput(const flecs::world& world, flecs::entity parent);

} // namespace game
