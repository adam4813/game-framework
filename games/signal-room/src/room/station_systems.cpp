#include "station_systems.hpp"

#include "engine/engine.hpp"
#include "greybox_catalogue.hpp"
#include "item_components.hpp"
#include "operator_components.hpp"
#include "room_components.hpp"
#include "station_components.hpp"
#include "station_job.hpp"

using namespace engine;

namespace signal_room {

void RegisterStationHolding(const flecs::world& world, const flecs::entity roomRoot) {
	world.system<Holding, const OperatorActions>("StationHolding")
		.with<Operator>()
		.write<Holding>()
		.kind(flecs::OnUpdate)
		.each([](flecs::iter& it, const size_t i, Holding& holding, const OperatorActions& actions) {
			const auto station = it.stage().entity(holding.station);
			const bool moved = actions.move != glm::vec2{0.0F} || actions.dash;
			const bool working =
				station.is_alive() && station.has<Job>() && station.get<Job>().phase == JobPhase::Running;
			if (!actions.interactHeld || moved || !working) {
				it.entity(i).remove<Holding>();
				return;
			}
			holding.since += it.delta_time();
		})
		.add<ecs::Pausable>()
		.child_of(roomRoot);
}

void RegisterStationSystems(const flecs::world& world, const flecs::entity roomRoot) {
	world.system<const OperatorActions>("StationInteraction")
		.with<Operator>()
		// Read as a field so the sync point after this frame's Target change comes before it.
		.with<Targets>(flecs::Wildcard)
		.in()
		// Its component and pair changes are commands: declaring them puts a sync point before the readers.
		.write<Carries>(flecs::Wildcard)
		.write<Holds>(flecs::Wildcard)
		.write<Holding>()
		.kind(flecs::OnUpdate)
		.each([holders =
				   world.query<const Holding>()](flecs::iter& it, const size_t i, const OperatorActions& actions) {
			if (!actions.interact) {
				return;
			}
			const auto station = it.pair(2).second();
			if (!station.has<Station>() || !station.has<Job>()) {
				return;
			}
			PressStation(it.stage(), it.entity(i), station, holders);
		})
		.add<ecs::Pausable>()
		.child_of(roomRoot);

	world.system("StationAutoGrab")
		.with<Job>()
		.write<Carries>(flecs::Wildcard)
		.write<Holds>(flecs::Wildcard)
		.kind(flecs::OnUpdate)
		.each([operators = world.query_builder<const Operator>().with<Targets>(flecs::Wildcard).build()](
				  flecs::iter& it,
				  const size_t i
			  ) {
			if (it.stage().get<RoomOptions>().autoGrab && it.entity(i).get<Job>().phase == JobPhase::Done) {
				AutoGrabOutput(it.stage(), it.entity(i), operators);
			}
		})
		.add<ecs::Pausable>()
		.child_of(roomRoot);

	world.system("StationItemSlide")
		.with<Job>()
		.kind(flecs::OnUpdate)
		.each([](flecs::iter& it, const size_t i) {
			const auto station = it.entity(i);
			const auto* model = it.stage().get<GreyboxCatalogue>().stations.Get(station.get<Station>().kind);
			const auto phase = station.get<Job>().phase;
			if (model == nullptr || !model->itemSlide || (phase != JobPhase::Running && phase != JobPhase::Done)) {
				return;
			}
			const auto& slide = *model->itemSlide;
			const float t = phase == JobPhase::Done ? 1.0F : station.get<Job>().progress;
			const auto position = station.get<spatial::Transform>().position + glm::mix(slide.from, slide.to, t);
			station.each<Holds>([&](const flecs::entity item) { item.get_mut<spatial::Transform>().position = position; });
		})
		.add<ecs::Pausable>()
		.child_of(roomRoot);

	world.system("StationJobProgress")
		.with<Job>()
		.write<Holds>(flecs::Wildcard)
		.kind(flecs::OnUpdate)
		.each([holders = world.query<const Holding>()](flecs::iter& it, const size_t i) {
			const auto station = it.entity(i);
			const bool held = holders.find([&](const Holding& holding) { return holding.station == station.id(); });
			AdvanceJob(it.stage(), station, it.delta_time(), held);
		})
		.add<ecs::Pausable>()
		.child_of(roomRoot);
}

} // namespace signal_room
