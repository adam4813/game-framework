#pragma once

// Internal to the networking module: Replicated Components as parts of Latest state. The parts after movement's two are
// the marked types, sorted by name, so every build of the same declarations gives a type the same PartId.

#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

#include <flecs.h>

#include "fingerprint.hpp"
#include "latest_state.hpp"
#include "replicated_components.hpp"

namespace engine::networking {

inline constexpr PartId kFirstComponentPart = 2;

struct MarkedType {
	std::string name; // the type's full Flecs path
	detail::ReplicatedType type;
	Delivery delivery{Delivery::Latest};
	bool tag{false};
};

// The type at `part`, and the Ordered types' parts. Both seal the registry.
const MarkedType& MarkedAt(const flecs::world& world, PartId part);
const std::vector<PartId>& OrderedParts(const flecs::world& world);

// Whether an Ordered type has been registered, without sealing the registry.
bool AnyOrderedType(const flecs::world& world);

// A value in the binary encoding, which is empty for a tag. Nothing for a value that can't be sent.
std::optional<std::vector<std::byte>>
EncodeMarked(const flecs::world& world, const MarkedType& marked, const void* value);

// A fresh value holding `bytes`, or null when they don't decode.
std::shared_ptr<void>
DecodeMarked(const flecs::world& world, const MarkedType& marked, std::span<const std::byte> bytes);

void WarnUnencodable(const flecs::world& world, const MarkedType& marked, flecs::entity entity);

// The module's setup: the registry singleton.
void RegisterComponentParts(const flecs::world& world);

// Every kind of part, by PartId: movement's, then the marked types. Seals the registry.
const std::vector<PartType>& PartTypes(const flecs::world& world);

// Adds every marked type, sorted, with its fields. Seals the registry.
void HashReplicatedTypes(const flecs::world& world, Fingerprint& fingerprint);

// Adds to `had` each marked type that `entity` owns, so that a later removal is sent. Neither this nor NoteGivenBy
// seals the registry.
void NoteOwned(const flecs::world& world, flecs::entity entity, std::set<flecs::entity_t>& had);

// As NoteOwned, for what an instance of `prefab` is given a copy of.
void NoteGivenBy(const flecs::world& world, flecs::entity prefab, std::set<flecs::entity_t>& had);

// Appends the Latest components `entity` owns, and a removed part for each in `had` that it no longer does. What it
// inherits from its prefab isn't its own. Adds what it owns to `had`.
void CaptureComponents(const flecs::world& world, flecs::entity entity, std::set<flecs::entity_t>& had, Parts& parts);

// Sets, adds and removes on `entity`, through `stage`, what `changed` says, where that differs from what it has.
void WriteComponents(
	const flecs::world& world,
	const flecs::world& stage,
	flecs::entity_t entity,
	const Parts& changed
);

} // namespace engine::networking
