#pragma once

#include <functional>
#include <memory>

#include <flecs.h>

#include "app/deferred_task_queue.hpp"
#include "core/module_registry.hpp"
#include "platform/platform.hpp"

namespace engine::render {
class Renderer;
} // namespace engine::render

namespace engine {

// Non-owning handle to the EngineContext, published as a Flecs singleton so world-only code
// (e.g. the game module, which Flecs constructs with just a flecs::world&) can reach the
// platform, deferred task queue, and other context-level services without a global.
struct EngineContextRef {
	class EngineContext* ptr{nullptr};
};

// This centralizes initialization order and dependency management, enabling proper DI.
class EngineContext {
public:
	// `platform` may be null: the world then runs on a HeadlessPlatform (asset directory "."), so PlatformRef is never
	// null. A headless world that loads files by asset path passes a HeadlessPlatform with its asset directory.
	explicit EngineContext(std::unique_ptr<platform::Platform> platform = nullptr);
	~EngineContext();

	// Accessors
	flecs::world* GetWorld() { return &world_; }
	[[nodiscard]] const flecs::world* GetWorld() const { return &world_; }

	platform::Platform* GetPlatform() { return platform_.get(); }
	[[nodiscard]] const platform::Platform* GetPlatform() const { return platform_.get(); }

	// What draws the world's RenderFrame each Frame (App::Tick), or null for a world nothing draws (a server, the
	// tests). Set after the window exists; reset it (null) before the window closes, since it holds GPU resources.
	void SetRenderer(std::unique_ptr<render::Renderer> renderer);
	render::Renderer* GetRenderer() { return renderer_.get(); }

	DeferredTaskQueue& GetDeferredTaskQueue() { return deferredTasks_; }
	[[nodiscard]] const DeferredTaskQueue& GetDeferredTaskQueue() const { return deferredTasks_; }

	// Registry of optional engine modules. Game code calls Import() here to opt into
	// subsystems (physics, AI, pathfinding, etc.) rather than all modules loading unconditionally.
	core::ModuleRegistry& GetModuleRegistry() { return moduleRegistry_; }
	[[nodiscard]] const core::ModuleRegistry& GetModuleRegistry() const { return moduleRegistry_; }

private:
	std::unique_ptr<platform::Platform> platform_;
	std::unique_ptr<render::Renderer> renderer_;
	flecs::world world_;
	DeferredTaskQueue deferredTasks_;
	core::ModuleRegistry moduleRegistry_;
};

} // namespace engine
