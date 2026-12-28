#pragma once

#include <flecs.h>

namespace game {

// Singleton: the Cube scene's draw-call stress, reflected so the Remote API can set the count and read the frame time
// (the parity bar's stress rows, #299). The scene respawns the cubes when `items` changes.
struct CubeStress {
	int items{0};         // stress cubes, all in view; 0 is off. Keys 7, 8 and 9 pick 0, 5,200 and 20,000
	bool uncapped{false}; // run Frames as fast as the machine allows, to measure
	float frame_ms{0.0F}; // average over the last window
};

// Tag: a stress parent the scene's system spins, so its four children's WorldTransforms change every Frame.
struct CubeStressMover {};

// Registers CubeStress and CubeStressMover. Call once, before the Cube scene is activated.
void RegisterCubeStress(const flecs::world& world);

// Spawns `items` cubes under a new child of `parent`, in a grid filling the Cube scene's view, and returns that child (destroy it to
// remove them). The mix spreads the cubes over many tables, as the extraction spike's `mixed` scene did: 40% stand alone
// with one of six shared materials, 20% carry their own Material, and 40% are four to a spinning parent sharing one.
flecs::entity SpawnCubeStress(const flecs::world& world, flecs::entity parent, int items);

} // namespace game
