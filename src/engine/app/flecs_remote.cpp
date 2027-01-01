#include "flecs_remote.hpp"

#include <charconv>
#include <string>
#include <string_view>
#include <vector>

#include <spdlog/spdlog.h>

#include "engine/core/core.hpp"
#include "engine/ecs/ecs.hpp"

namespace engine {

#if defined(ENGINE_NO_REST_API)

void InitializeRemoteAPI(flecs::world& world, int /*default_rest_port*/, RestPortEnv /*port_env*/) {
	ecs::Log(world).info("[FlecsRemote] REST API compiled out (ENGINE_NO_REST_API)");
}

#else

namespace {

// The REST port: kRestPortEnv when it holds a valid port number, else `fallback`.
int ResolveRestPort(const int fallback) {
	const auto env = core::ReadEnv(kRestPortEnv);
	if (!env) {
		return fallback;
	}
	const std::string_view text{*env};
	int port = 0;
	const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), port);
	if (ec != std::errc{} || end != text.data() + text.size() || port <= 0 || port > 65535) {
		spdlog::warn("[FlecsRemote] Ignoring {}='{}' (not a port number); using {}", kRestPortEnv, text, fallback);
		return fallback;
	}
	return port;
}

} // namespace

void InitializeRemoteAPI(flecs::world& world, const int default_rest_port, const RestPortEnv port_env) {
	const int rest_port = port_env == RestPortEnv::Honor ? ResolveRestPort(default_rest_port) : default_rest_port;
	ecs::Log(world).info("[FlecsRemote] REST API on port {}", rest_port);
	world.import<flecs::stats>();

	// The stats addon installs a pipeline monitor that calls ecs_pipeline_stats_get() every frame for
	// every pipeline entity. This engine runs a separate custom pipeline per scene; when a scene is
	// switched away from, its now-inactive pipeline keeps a stale execution plan while its systems go
	// inactive, and that function then asserts (`pip_count == i_system`). We don't consume pipeline
	// stats (the system-stats overlay reads per-system stats directly), so disable just the pipeline
	// monitor systems while keeping the world/system monitors the REST explorer uses. Collect first,
	// then disable, so we don't mutate entities mid-iteration.
	std::vector<flecs::entity> pipeline_monitors;
	world.component<flecs::PipelineStats>().children([&pipeline_monitors](const flecs::entity child) {
		if (child.has(flecs::System)) {
			pipeline_monitors.push_back(child);
		}
	});
	for (const flecs::entity& monitor : pipeline_monitors) {
		monitor.disable();
	}

	world.set<flecs::Rest>({
		.port = static_cast<uint16_t>(rest_port),
		// This machine only, which also keeps Windows Firewall from asking. On the heap: Flecs frees it.
		.ipaddr = ecs_os_strdup("127.0.0.1"),
		.impl = nullptr,
	});
}

#endif // ENGINE_NO_REST_API

} // namespace engine
