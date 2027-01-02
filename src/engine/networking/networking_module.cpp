#include "networking_module.hpp"

#include <nlohmann/json.hpp>

#include "component_parts.hpp"
#include "engine/core/core.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/level/level.hpp"
#include "message_registry.hpp"
#include "network_role.hpp"
#include "ordered.hpp"
#include "replication.hpp"
#include "session_state.hpp"

namespace engine::networking {

namespace {

// Level JSON's "replicated": {} tags the entity; {"movement": false} also leaves its movement to the game.
void RegisterLevelLoaders(const flecs::world& world) {
	flecs::world(world.c_ptr()).import<level::LevelModule>();
	level::RegisterComponentLoader(world, "replicated", [](const flecs::entity entity, const nlohmann::json& json) {
		const bool movement = json.value("movement", true); // throws, and so skips, for a value that isn't an object
		entity.add<Replicated>();
		if (!movement) {
			entity.add<NoMovementReplication>();
		}
	});
}

} // namespace

NetworkingModule::NetworkingModule(const flecs::world& world) {
	ecs::RegisterPipelineTags(world);
	flecs::world(world.c_ptr()).import<core::CoreModule>(); // reflects the std::string members below
	world.component<NetworkRole>();
	world.component<JoinProgress>();
	world.component<NetworkFailure>();
	world.component<NetworkStatus>()
		.member(&NetworkStatus::role, "role")
		.member(&NetworkStatus::frozen, "frozen")
		.member(&NetworkStatus::hosting, "hosting")
		.member(&NetworkStatus::progress, "progress")
		.member(&NetworkStatus::failure, "failure")
		.member(&NetworkStatus::failureText, "failure_text")
		.member(&NetworkStatus::failureCode, "failure_code")
		.member(&NetworkStatus::level, "level")
		.member(&NetworkStatus::levelNumber, "level_number")
		.member(&NetworkStatus::serverSilenceSeconds, "server_silence_seconds");

	world.component<NetworkSettings>()
		.member(&NetworkSettings::localClient, "local_client")
		.member(&NetworkSettings::version, "version")
		.member(&NetworkSettings::sendInterval, "send_interval")
		.member(&NetworkSettings::silenceSeconds, "silence_seconds")
		.member(&NetworkSettings::interpolationDelaySeconds, "interpolation_delay_seconds")
		.member(&NetworkSettings::extrapolationSeconds, "extrapolation_seconds")
		.member(&NetworkSettings::correctionSeconds, "correction_seconds")
		.member(&NetworkSettings::clockSnapSeconds, "clock_snap_seconds")
		.member(&NetworkSettings::teleportSpeed, "teleport_speed");
	world.component<PlaybackClock>()
		.member(&PlaybackClock::tick, "tick")
		.member(&PlaybackClock::delaySeconds, "delay_seconds");
	world.component<NoInterpolation>();
	world.component<SessionEnd>().member(&SessionEnd::kind, "kind").member(&SessionEnd::text, "text");
	world.component<Client>();
	world.component<LocalClient>();
	// Registered here alone, so a game without networking pays nothing: the scene and level modules tag only when it is.
	world.component<ecs::LevelEntity>().add(flecs::OnInstantiate, flecs::DontInherit);
	world.set<NetworkSettings>({});

	SetNetworkRole(world, NetworkRole::Server);
	RegisterMessaging(world);
	RegisterSessions(world); // after, so the Local Client exists before anything is received
	RegisterComponentParts(world);
	RegisterReplication(world);
	RegisterOrdered(world);
	RegisterLevelLoaders(world);
}

void SetNetworkRole(const flecs::world& world, const NetworkRole role, const bool frozen) {
	const auto* current = world.try_get<NetworkStatus>();
	NetworkStatus status = current == nullptr ? NetworkStatus{} : *current;
	status.role = role;
	status.frozen = frozen;
	world.set<NetworkStatus>(status);
	ecs::RunningRole running = ecs::RunningRole::Neither;
	if (!frozen) {
		running = role == NetworkRole::Server ? ecs::RunningRole::Server : ecs::RunningRole::RemoteClient;
	}
	ecs::SetRunningRole(world, running);
}

} // namespace engine::networking
