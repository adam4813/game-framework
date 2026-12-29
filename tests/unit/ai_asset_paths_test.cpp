// The AI files a level names (a behavior tree, FSM states, utility and GOAP actions) are asset paths: they load from the
// AssetRoot, wherever the process runs.

#include <gtest/gtest.h>

#include "engine/ai/ai.hpp"
#include "engine/engine.hpp"
#include "engine_world.hpp"
#include "temp_directory.hpp"

namespace {

TEST(AiAssetPaths, EveryAiFileALevelNamesLoadsFromTheAssetRoot) {
	const test_support::TempDirectory assets{"ai_asset_paths"};
	assets.Write("ai/tree.json", R"({"nodes": [{"id": 1, "type": "action", "handler": "Wander"}]})");
	assets.Write("ai/states.json", R"({"states": [{"name": "Patrol"}]})");
	assets.Write("ai/utility.json", R"({"actions": [{"name": "Eat"}]})");
	assets.Write("ai/goap.json", R"({"actions": [{"name": "PickUp"}]})");
	const test_support::EngineWorld w(assets.Path().generic_string(), [](engine::EngineContext& ctx) {
		ctx.GetModuleRegistry().Import(*ctx.GetWorld(), {"ai"});
	});

	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [{"name": "Npc", "components": {
		"behavior_tree": {"file": "ai/tree.json"},
		"fsm_agent": {"file": "ai/states.json", "initial_state": "Patrol"},
		"utility_agent": {"file": "ai/utility.json"},
		"goap_agent": {"actions_file": "ai/goap.json"}
	}}]})");

	const flecs::entity npc = w.World().lookup("Npc");
	ASSERT_TRUE(npc.is_valid());
	EXPECT_EQ(npc.get<engine::ai::BehaviorTree>().tree.NodeCount(), 1U);
	ASSERT_EQ(npc.get<engine::ai::FSMAgent>().states.size(), 1U);
	EXPECT_EQ(npc.get<engine::ai::FSMAgent>().states[0].name, "Patrol");
	ASSERT_EQ(npc.get<engine::ai::UtilityAgent>().actions.size(), 1U);
	EXPECT_EQ(npc.get<engine::ai::UtilityAgent>().actions[0].name, "Eat");
	ASSERT_EQ(npc.get<engine::ai::GOAPAgent>().available_actions.size(), 1U);
	EXPECT_EQ(npc.get<engine::ai::GOAPAgent>().available_actions[0].name, "PickUp");
}

} // namespace
