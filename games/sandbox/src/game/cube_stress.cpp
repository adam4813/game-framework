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

// The grid starts behind the demo's floor and runs away from the Camera at (0, 5, 5), one cube or one group per cell.
constexpr float kCellSize = 0.5F;
constexpr float kGridNearZ = -3.0F;
constexpr float kCubeSize = 0.25F;
constexpr float kGroupCubeSize = 0.15F;
constexpr float kGroupOffset = 0.12F; // a group's children sit in a 2 x 2 square this far from its center
constexpr float kRestY = kCubeSize / 2.0F;

constexpr std::array<core::Rgba, 6> kMaterialColors{{
	{.r = 230, .g = 90, .b = 70, .a = 255},
	{.r = 240, .g = 190, .b = 70, .a = 255},
	{.r = 90, .g = 190, .b = 110, .a = 255},
	{.r = 70, .g = 150, .b = 230, .a = 255},
	{.r = 170, .g = 100, .b = 220, .a = 255},
	{.r = 220, .g = 220, .b = 220, .a = 255},
}};

// Places one cube or group per cell, in rows of `side` cells centered on x = 0.
struct Grid {
	int side;
	int placed{0};

	glm::vec3 Next() {
		const int i = placed++;
		const int column = i % side;
		const int row = i / side;
		const float x = (static_cast<float>(column) - static_cast<float>(side) / 2.0F) * kCellSize;
		const float z = kGridNearZ - static_cast<float>(row) * kCellSize;
		return {x, kRestY, z};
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

	// Six flag combinations, so the shared materials make six batch keys.
	std::array<flecs::entity, kMaterialColors.size()> materials;
	for (size_t i = 0; i < materials.size(); ++i) {
		materials[i] = world.entity().child_of(root).set<render::Material>(
			{.color = kMaterialColors[i],
			 .cast_shadow = (i & 1U) == 0,
			 .unlit = (i & 2U) != 0,
			 .double_sided = (i & 4U) != 0}
		);
	}

	const int shared = items * 4 / 10;
	const int inlined = items * 2 / 10;
	const int groups = (items - shared - inlined) / 4;
	Grid grid{
		.side = std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<float>(shared + inlined + groups)))))
	};

	const render::CubePrimitive cube{.size = glm::vec3{kCubeSize}};
	for (int i = 0; i < shared; ++i) {
		std::ignore = world.entity()
						  .child_of(root)
						  .set<spatial::Transform>({.position = grid.Next()})
						  .set(cube)
						  .add<render::RenderWith>(materials[static_cast<size_t>(i) % materials.size()]);
	}
	for (int i = 0; i < inlined; ++i) {
		const auto shade = static_cast<uint8_t>(i % 256);
		std::ignore = world.entity()
						  .child_of(root)
						  .set<spatial::Transform>({.position = grid.Next()})
						  .set(cube)
						  .set<render::Material>({.color = {.r = shade, .g = 90, .b = 90, .a = 255}});
	}
	const render::CubePrimitive small{.size = glm::vec3{kGroupCubeSize}};
	for (int g = 0; g < groups; ++g) {
		const auto mover =
			world.entity().child_of(root).set<spatial::Transform>({.position = grid.Next()}).add<CubeStressMover>();
		for (int c = 0; c < 4; ++c) {
			const glm::vec3 offset{
				(c & 1) != 0 ? kGroupOffset : -kGroupOffset,
				0.0F,
				(c & 2) != 0 ? kGroupOffset : -kGroupOffset
			};
			std::ignore = world.entity()
							  .child_of(mover)
							  .set<spatial::Transform>({.position = offset})
							  .set(small)
							  .add<render::RenderWith>(materials[static_cast<size_t>(g) % materials.size()]);
		}
	}
	return root;
}

} // namespace game
