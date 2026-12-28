#include "cube_stress.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <tuple>

#include <glm/glm.hpp>

#include "engine/engine.hpp"

using namespace engine;

namespace game {

namespace {

// The grid fills a plane facing the demo level's Camera (assets/levels/demo.level.json: at (0, 5, 5), looking at the
// origin with a 60 degree vertical field of view), kPlaneDistance in front of it, so every item is in view and drawn.
// Move the camera and the grid no longer fills the view. One cube or one group per cell; the cells shrink as the count
// grows.
constexpr glm::vec3 kCameraEye{0.0F, 5.0F, 5.0F};
constexpr float kPlaneDistance = 4.0F;
constexpr float kPlaneHeight = 4.2F; // a little inside the 4.62 m the view spans at that distance
constexpr float kPlaneWidth = kPlaneHeight * 16.0F / 9.0F;
constexpr float kCubeFill = 0.5F;      // a cube's size, in cells
constexpr float kGroupCubeFill = 0.3F; // a group child's size, in cells
constexpr float kGroupOffset = 0.24F;  // a group's children sit in a 2 x 2 square this far from its center, in cells
constexpr float kNoOpCutoff = 0.5F;

constexpr std::array<core::Rgba, 6> kMaterialColors{{
	{.r = 230, .g = 90, .b = 70, .a = 255},
	{.r = 240, .g = 190, .b = 70, .a = 255},
	{.r = 90, .g = 190, .b = 110, .a = 255},
	{.r = 70, .g = 150, .b = 230, .a = 255},
	{.r = 170, .g = 100, .b = 220, .a = 255},
	{.r = 220, .g = 220, .b = 220, .a = 255},
}};

// Places one cube or group per cell, row by row over the plane facing the Camera.
struct Grid {
	int columns;
	int rows;
	float cell;
	int placed{0};

	explicit Grid(const int cells) :
			columns(ColumnsFor(cells)), rows(std::max(1, (cells + columns - 1) / columns)),
			cell(kPlaneWidth / static_cast<float>(columns)) {}

	// Square cells over the plane's aspect: columns / rows = width / height.
	static int ColumnsFor(const int cells) {
		const float columns = std::ceil(std::sqrt(static_cast<float>(cells) * kPlaneWidth / kPlaneHeight));
		return std::max(1, static_cast<int>(columns));
	}

	glm::vec3 Next() {
		const glm::vec3 forward = glm::normalize(-kCameraEye);
		const glm::vec3 right{1.0F, 0.0F, 0.0F};
		const glm::vec3 up = glm::cross(right, forward);
		const int i = placed++;
		const int column = i % columns;
		const int row = i / columns;
		const float x = (static_cast<float>(column) + 0.5F - static_cast<float>(columns) / 2.0F) * cell;
		const float y = (static_cast<float>(rows) / 2.0F - static_cast<float>(row) - 0.5F) * cell;
		return kCameraEye + forward * kPlaneDistance + right * x + up * y;
	}
};

} // namespace

void RegisterCubeStress(const flecs::world& world) {
	world.component<CubeStress>().member<int>("items").member<bool>("uncapped").member<float>("frame_ms");
	world.component<CubeStressMover>();
	world.set<CubeStress>({});
}

flecs::entity SpawnCubeStress(const flecs::world& world, const flecs::entity parent, const int items) {
	const auto root = world.entity().child_of(parent).set<spatial::Transform>({});

	// Six flag combinations, so the shared materials make six batch keys. None casts a shadow: raylib would draw planar
	// shadows the WebGPU build has none of until phase 4, which would tilt the comparison. A cutoff discards nothing on
	// an untextured cube (it tests the texture's alpha), but it is part of the key.
	std::array<flecs::entity, kMaterialColors.size()> materials;
	for (size_t i = 0; i < materials.size(); ++i) {
		materials[i] = world.entity().child_of(root).set<render::Material>(
			{.color = kMaterialColors[i],
			 .cast_shadow = false,
			 .unlit = (i & 2U) != 0,
			 .double_sided = (i & 4U) != 0,
			 .alpha_cutoff = (i & 1U) != 0 ? kNoOpCutoff : 0.0F}
		);
	}

	const int shared = items * 4 / 10;
	const int inlined = items * 2 / 10;
	const int groups = (items - shared - inlined) / 4;
	Grid grid(shared + inlined + groups);

	const render::CubePrimitive cube{.size = glm::vec3{kCubeFill * grid.cell}};
	for (int i = 0; i < shared; ++i) {
		std::ignore = world.entity()
						  .child_of(root)
						  .set<spatial::Transform>({.position = grid.Next()})
						  .set(cube)
						  .add<render::RenderWith>(materials[static_cast<size_t>(i) % materials.size()]);
	}
	for (int i = 0; i < inlined; ++i) {
		const auto shade = static_cast<uint8_t>(i % 256);
		std::ignore =
			world.entity()
				.child_of(root)
				.set<spatial::Transform>({.position = grid.Next()})
				.set(cube)
				.set<render::Material>({.color = {.r = shade, .g = 90, .b = 90, .a = 255}, .cast_shadow = false});
	}
	const render::CubePrimitive small{.size = glm::vec3{kGroupCubeFill * grid.cell}};
	const float offset = kGroupOffset * grid.cell;
	for (int g = 0; g < groups; ++g) {
		const auto mover =
			world.entity().child_of(root).set<spatial::Transform>({.position = grid.Next()}).add<CubeStressMover>();
		for (int c = 0; c < 4; ++c) {
			const glm::vec3 position{(c & 1) != 0 ? offset : -offset, 0.0F, (c & 2) != 0 ? offset : -offset};
			std::ignore = world.entity()
							  .child_of(mover)
							  .set<spatial::Transform>({.position = position})
							  .set(small)
							  .add<render::RenderWith>(materials[static_cast<size_t>(g) % materials.size()]);
		}
	}
	return root;
}

} // namespace game
