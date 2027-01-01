#pragma once

#include <flecs.h>

namespace engine::ecs {

// Role tags on a *system*: which kind of world runs it. A system with neither runs in every role, and one with both
// runs in none. A tag is permanent: removing it doesn't bring the system back until the next role change, and a system
// left with neither tag stays off.
struct ServerOnly {};       // runs where the world owns the simulation, which every world does until told otherwise
struct RemoteClientOnly {}; // runs where another world owns it

// Put by the engine on the systems that don't fit the running role; every pipeline skips it. Don't add or remove it.
struct OutOfRole {};

// Which kind of tagged system runs, a singleton. Change it with SetRunningRole.
enum class RunningRole : int {
	Server,
	RemoteClient,
	Neither, // untagged systems only
};

// Switches which tagged systems run, in every pipeline of every scene. Inside a system (pass it.stage()) RunningRole
// reads the new value at once, while its OnSet observers and the switch of the systems wait for the next sync point.
// Needs RegisterPipelineTags.
//
// Observers aren't in a pipeline, so these tags don't gate them: one that depends on the role reads RunningRole.
void SetRunningRole(const flecs::world& world, RunningRole role);

// RegisterPipelineTags calls this. Idempotent.
void RegisterRoleTags(const flecs::world& world);

} // namespace engine::ecs
