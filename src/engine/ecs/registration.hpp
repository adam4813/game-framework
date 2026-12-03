#pragma once

#include <flecs.h>

namespace engine::ecs {

/**
 * Whether `T` is registered on `world` (`world.component<T>()` has run there).
 *
 * The build defines FLECS_CPP_NO_AUTO_REGISTRATION, so any Flecs C++ call that names an unregistered type
 * (`has<T>()`, `try_get<T>()`, `set<T>()`) asserts. Code that runs on worlds with and without a module (an optional
 * module's singleton, a logger a bare test world never set) asks this first. Never registers anything, so it is safe
 * inside a system, where `world` is a stage.
 */
template<typename T>
[[nodiscard]] bool IsRegistered(const flecs::world& world) {
	return flecs::_::type<T>::registered(world.c_ptr());
}

/// `world.has<T>()` for a singleton that may never have been registered: false rather than an assert.
template<typename T>
[[nodiscard]] bool HasSingleton(const flecs::world& world) {
	return IsRegistered<T>(world) && world.has<T>();
}

} // namespace engine::ecs
