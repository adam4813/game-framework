#include "ai_module.hpp"

#include <flecs.h>

#include "engine/ecs/ecs.hpp"

#include "bt/bt_module.hpp"
#include "fsm/fsm_module.hpp"
#include "goap/goap_module.hpp"
#include "steering/steering_module.hpp"
#include "utility/utility_module.hpp"

namespace engine::ai {

AIModule::AIModule(flecs::world& world) {
	world.import<BTModule>();
	world.import<GOAPModule>();
	world.import<FSMModule>();
	world.import<UtilityModule>();
	world.import<SteeringModule>();

	ecs::Log(world).info("[AIModule] Registered all AI systems (BT, GOAP, FSM, Utility, Steering)");
}

} // namespace engine::ai
