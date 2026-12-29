#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"

using engine::core::Blackboard;

namespace {

// A Blackboard is core's: a level authors one and a script uses it in a world without the AI module.
TEST(Blackboard, ALevelAndAScriptShareOneWithoutTheAiModule) {
	const test_support::EngineWorld w;
	const flecs::entity parent = w.World().entity("Level");
	const int count = engine::level::LoadLevelFromSource(
		w.World(),
		R"({"entities": [{"name": "State", "components": {"blackboard":
		{"floats": {"charge": 0.5}, "bools": {"armed": true}, "strings": {"stack": "x3"}}}}]})",
		parent
	);
	ASSERT_EQ(count, 1);
	const flecs::entity state = parent.lookup("State");
	ASSERT_TRUE(state.has<Blackboard>());

	w.World().entity("Script").child_of(state).set<engine::scripting::ScriptComponent>({.inline_source = R"(
		void OnInit(Entity self) {
			Blackboard@ bb = self.GetBlackboard();
			if (bb.GetBool("armed", false) && bb.GetString("stack", "") == "x3") {
				bb.SetFloat("charge", bb.GetFloat("charge", 0.0f) * 2.0f);
			}
		}
	)"});
	engine::fixed_step::RunFrame(w.World(), 1.0F / 60.0F);

	EXPECT_FLOAT_EQ(state.get<Blackboard>().GetFloat("charge"), 1.0F);
}

} // namespace
