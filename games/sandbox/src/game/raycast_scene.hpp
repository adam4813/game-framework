#pragma once

#include <cstdint>
#include <string>

#include <flecs.h>
#include <glm/glm.hpp>

#include "engine/engine.hpp"

namespace game {

// Identity tag for the physics raycast demo scene.
struct RaycastSceneTag {};

// Singleton: the demo's controls and the result of its ray, reflected so the Remote API can aim the ray and read
// what it hit. The first six fields are inputs, the rest the last cast's result.
struct RaycastDemo {
	bool sweep{true};            // swing the ray back and forth; off, it stays at `angle_deg`
	float angle_deg{0.0F};       // aim, degrees from straight ahead (+Z), positive toward +X
	bool skip_characters{false}; // filter out the Player layer, so the ray passes through characters
	float max_distance{30.0F};
	bool sphere_cast{false}; // sweep a sphere of `sphere_radius` instead of casting a ray
	float sphere_radius{0.5F};
	bool hit{false};
	uint64_t hit_entity{0};
	std::string hit_name;
	glm::vec3 hit_point{0.0F};
	glm::vec3 normal{0.0F};
	float distance{0.0F};
};

// Demo of physics raycasts (hit-scan) and sphere casts: a ray swings across a crate (rigid body), a guard (character
// inner body) and a wall, and the scene marks the nearest hit with a sphere, a normal line and a readout of the entity
// hit. Space pauses the sweep, L filters characters out by layer, C swaps the ray for a sphere cast, which also shows
// the sphere where it stopped. Authored in assets/levels/raycast_demo.level.json. Escape returns to the title.
class RaycastScene : public engine::scene::SceneBase {
public:
	// Registers RaycastDemo. Call once, before the scene is activated.
	static void RegisterComponents(const flecs::world& world);

	void InitializePipeline(const flecs::world& world) override;
	void Load(flecs::world& world) override;
	void HandleInput(const flecs::world& world, const engine::input::InputState& input) override;
	void Tick(const flecs::world& world, float deltaTime) override;
	void
	DrawUI(const flecs::world& world, const engine::input::InputState& input, engine::draw2d::DrawList& list) override;
	void Unload(flecs::world& world) override;

private:
	flecs::entity sceneRoot_;
	flecs::entity marker_;
	flecs::entity sweptSphere_; // the cast sphere where it stopped (sphere cast only)
	float sweepTime_{0.0F};
};

} // namespace game
