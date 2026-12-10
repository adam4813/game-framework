#pragma once

#include <flecs.h>

namespace engine::window {

/// Registers the Window's singletons and events, and the script globals over them. The EngineContext sets WindowRef
/// before importing it; Canvas and AssetRoot are read from that Window once, here.
class WindowModule {
public:
	explicit WindowModule(const flecs::world& world);
};

} // namespace engine::window
