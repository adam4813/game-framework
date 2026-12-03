#include "world_logger.hpp"

#include <utility>

#include "registration.hpp"

#include <spdlog/spdlog.h>

namespace engine::ecs {

void SetWorldLogger(flecs::world& world, const std::string& name) {
	const auto& fallback = *spdlog::default_logger_raw();
	auto logger = std::make_shared<spdlog::logger>(name, fallback.sinks().begin(), fallback.sinks().end());
	logger->set_level(fallback.level());
	logger->flush_on(fallback.flush_level());
	world.component<WorldLogger>();
	world.set<WorldLogger>({std::move(logger)});
}

spdlog::logger& Log(const flecs::world& world) {
	// A bare world (a test, a tool) may never have registered WorldLogger, so it has no logger of its own.
	if (!IsRegistered<WorldLogger>(world)) {
		return *spdlog::default_logger_raw();
	}
	if (const auto* own = world.try_get<WorldLogger>(); own != nullptr && own->logger) {
		return *own->logger;
	}
	return *spdlog::default_logger_raw();
}

} // namespace engine::ecs
