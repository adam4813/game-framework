#include "role_tags.hpp"

#include <vector>

#include "registration.hpp"

namespace engine::ecs {

// Every system with a role tag, disabled ones included. A singleton, since a stage can't build a query.
struct RoleTaggedSystems {
	flecs::query<> query;
};

namespace {

void ApplyRole(const flecs::entity system, const RunningRole role) {
	const bool fits = (!system.has<ServerOnly>() || role == RunningRole::Server)
					  && (!system.has<RemoteClientOnly>() || role == RunningRole::RemoteClient);
	if (fits) {
		system.remove<OutOfRole>();
	}
	else {
		system.add<OutOfRole>();
	}
}

template<typename Tag>
void ApplyRoleWhenTagged(const flecs::world& world) {
	world.observer()
		.with<Tag>()
		.event(flecs::OnAdd)
		.yield_existing()
		.query_flags(EcsQueryMatchDisabled)
		.each([](const flecs::entity system) { ApplyRole(system, system.world().get<RunningRole>()); });
}

} // namespace

void RegisterRoleTags(const flecs::world& world) {
	if (IsRegistered<RunningRole>(world)) {
		return;
	}
	world.component<ServerOnly>();
	world.component<RemoteClientOnly>();
	world.component<OutOfRole>();
	world.component<RunningRole>();
	world.component<RoleTaggedSystems>();
	world.set<RunningRole>(RunningRole::Server);

	// At the root: the first caller is often a module constructor, whose scope would own them.
	flecs::world root = world;
	const flecs::entity scope = root.set_scope(flecs::entity{});
	root.set<RoleTaggedSystems>({root.query_builder<>()
									 .with<ServerOnly>()
									 .oper(flecs::Or)
									 .with<RemoteClientOnly>()
									 .query_flags(EcsQueryMatchDisabled)
									 .build()});
	ApplyRoleWhenTagged<ServerOnly>(root);
	ApplyRoleWhenTagged<RemoteClientOnly>(root);
	root.set_scope(scope);
}

void SetRunningRole(const flecs::world& world, const RunningRole role) {
	world.set<RunningRole>(role);
	// Collected first: on the real world, moving a system to another table while the query iterates it isn't safe.
	std::vector<flecs::entity> systems;
	world.get<RoleTaggedSystems>().query.iter(world.c_ptr()).each([&systems](const flecs::entity system) {
		systems.push_back(system);
	});
	for (const flecs::entity system : systems) {
		ApplyRole(system, role);
	}
}

} // namespace engine::ecs
