#include "networking_module.hpp"

#include "engine/ecs/ecs.hpp"
#include "message_registry.hpp"
#include "network_role.hpp"

namespace engine::networking {

NetworkingModule::NetworkingModule(const flecs::world& world) {
	ecs::RegisterPipelineTags(world);
	world.component<NetworkRole>();
	world.component<NetworkStatus>().member(&NetworkStatus::role, "role").member(&NetworkStatus::frozen, "frozen");

	world.component<NetworkSettings>().member(&NetworkSettings::localClient, "local_client");
	world.component<Client>();
	world.component<LocalClient>();
	world.set<NetworkSettings>({});

	SetNetworkRole(world, NetworkRole::Server);
	RegisterMessaging(world);
}

void SetNetworkRole(const flecs::world& world, const NetworkRole role, const bool frozen) {
	world.set<NetworkStatus>({.role = role, .frozen = frozen});
	ecs::RunningRole running = ecs::RunningRole::Neither;
	if (!frozen) {
		running = role == NetworkRole::Server ? ecs::RunningRole::Server : ecs::RunningRole::RemoteClient;
	}
	ecs::SetRunningRole(world, running);
}

} // namespace engine::networking
