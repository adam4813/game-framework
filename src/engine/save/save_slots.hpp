#pragma once

#include <string>
#include <string_view>
#include <vector>

#include <flecs.h>

namespace engine::save {

// Save slots: what a game calls to keep a string (usually SaveToString's JSON) under a name, through the world's save
// backend (save_backend.hpp). A file per slot on desktop, a localStorage entry on the web, nowhere in a world with no
// backend set. A slot name is a simple identifier: an invalid one (IsValidSaveName) writes nothing and reads as
// missing. A world without the save module behaves as one with no backend.

void Write(const flecs::world& world, std::string_view name, std::string_view data);
// The slot's contents, or "" for a missing slot.
[[nodiscard]] std::string Read(const flecs::world& world, std::string_view name);
[[nodiscard]] bool Has(const flecs::world& world, std::string_view name);
void Delete(const flecs::world& world, std::string_view name);
// Every slot's name, sorted.
[[nodiscard]] std::vector<std::string> List(const flecs::world& world);

} // namespace engine::save
