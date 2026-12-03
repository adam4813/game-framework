#include "farm_components.hpp"

#include "creature_components.hpp"
#include "crop_growth_system.hpp"
#include "farm_world_scene.hpp"
#include "villager_components.hpp"

namespace game::farm {

void RegisterFarmComponents(const flecs::world& world) {
	// Farming and interaction.
	world.component<GrowthStage>();
	world.component<FacingDirection>();
	world.component<TilledSoil>();
	world.component<Crop>();
	world.component<Pickupable>();
	world.component<FarmInteractable>();
	world.component<Interactable>();
	world.component<InteractWith>();
	world.component<DoorOpen>();
	world.component<InteractionHint>();
	world.component<CropRegistry>();
	world.component<CropGrowthTracker>();
	world.component<MinimapTracked>();

	// Villagers.
	world.component<VillagerTag>();
	world.component<VillagerName>();
	world.component<VillagerSchedule>();
	world.component<DialogTrigger>();
	world.component<TownRoot>();

	// Creatures.
	world.component<CreatureTag>();
	world.component<CreatureKind>();
	world.component<CreatureWander>();
}

} // namespace game::farm
