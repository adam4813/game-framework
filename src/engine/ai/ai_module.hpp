#pragma once

#include <flecs.h>

namespace engine::ai {

/// AI module — umbrella that imports all AI sub-modules (BTModule, GOAPModule, FSMModule, UtilityModule,
/// SteeringModule).
///
/// Sub-modules are independently importable for opt-in system registration:
///   world.import<ai::BTModule>();        // BT systems only
///   world.import<ai::FSMModule>();       // FSM only
///   world.import<ai::AIModule>();        // all of them
class AIModule {
public:
	explicit AIModule(flecs::world& world);
};

} // namespace engine::ai
