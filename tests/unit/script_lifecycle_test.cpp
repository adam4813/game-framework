#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

namespace {

constexpr float kTickDt = 1.0F / 60.0F;

// What a test script records on its host.
struct ScriptProbe {
	int inits{0};
	int ticks{0};
	int destroyed{0};
	std::string text;
};

// A world with a "Host" entity carrying a ScriptProbe and one script child running `source`.
struct ScriptWorld {
	std::unique_ptr<engine::EngineContext> ctx = std::make_unique<engine::EngineContext>();
	flecs::entity script;
	// Callbacks scripts bound through SetPing, in binding order. Declared after ctx so it is released first.
	std::shared_ptr<std::vector<std::shared_ptr<engine::scripting::IScriptFunctionHandle>>> pings =
		std::make_shared<std::vector<std::shared_ptr<engine::scripting::IScriptFunctionHandle>>>();

	// The world the script's last NoteWorld() call received.
	std::shared_ptr<const flecs::world_t*> seenWorld = std::make_shared<const flecs::world_t*>(nullptr);

	explicit ScriptWorld(const char* source) {
		flecs::world& world = World();
		engine::scripting::RegisterCallbackFunctionForScripts(
			world,
			{.name = "SetPing",
			 .fixed_params = {},
			 .callback =
				 {.funcdef_name = "PingCallback",
				  .params = {{.type = engine::scripting::ScriptValueType::MakeInt(), .name = "amount"}}}},
			[bound = pings](
				engine::scripting::IScriptCallContext&,
				flecs::world&,
				engine::scripting::IScriptFunctionHandle* handle
			) {
				if (!handle) {
					return;
				}
				handle->AddRef();
				bound->emplace_back(handle, [](engine::scripting::IScriptFunctionHandle* h) { h->Release(); });
			}
		);
		world.component<ScriptProbe>()
			.member(&ScriptProbe::inits, "inits")
			.member(&ScriptProbe::ticks, "ticks")
			.member(&ScriptProbe::destroyed, "destroyed")
			.member(&ScriptProbe::text, "text");
		engine::scripting::RegisterComponentForScripts(world, world.component<ScriptProbe>());
		engine::scripting::RegisterGlobalConstantsForScripts(
			world,
			{{.name = "Quoted",
			  .type = engine::scripting::ScriptValueType::MakeString(),
			  .value_str = R"(say "hi" \o/)"}}
		);
		engine::scripting::RegisterGlobalFunctionForScripts(
			world,
			{.name = "NoteWorld", .return_type = engine::scripting::ScriptValueType::MakeVoid(), .params = {}},
			[seen = seenWorld](engine::scripting::IScriptCallContext&, const flecs::world& w) { *seen = w.c_ptr(); }
		);
		const auto host = world.entity("Host").set<ScriptProbe>({});
		script = world.entity().child_of(host);
		script.set<engine::scripting::ScriptComponent>({.inline_source = source});
	}

	void RunFrames(const int count) const {
		for (int i = 0; i < count; ++i) {
			engine::fixed_step::RunFrame(World(), kTickDt);
		}
	}

	// Fires every callback a script bound, as its owner would.
	void Ping(const int amount) const {
		for (const auto& handle : *pings) {
			const void* args[] = {&amount};
			handle->Invoke(World(), args, 1);
		}
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }
	[[nodiscard]] const ScriptProbe& Probe() const { return World().lookup("Host").get<ScriptProbe>(); }
	[[nodiscard]] const engine::scripting::ScriptComponent& Component() const {
		return script.get<engine::scripting::ScriptComponent>();
	}
};

// Counts ticks on its host (self) and throws on the second; OnDestroy marks the probe.
constexpr auto kThrowsInTick = R"(
	void Tick(Entity self, float dt) {
		ScriptProbe@ p = self.GetScriptProbe();
		p.ticks += 1;
		if (p.ticks == 2) { int[] none; none[3] = 1; }
	}
	void OnDestroy(Entity self) { self.GetScriptProbe().destroyed = 1; }
)";

TEST(ScriptLifecycle, ScriptSelfIsTheHostEntity) {
	const ScriptWorld w(R"(
		void OnInit(Entity self) { self.GetScriptProbe().text = self.GetName(); }
	)");
	w.RunFrames(1);
	EXPECT_EQ(w.Probe().text, "Host");
}

TEST(ScriptLifecycle, AScriptThatThrowsInTickIsDisabledAndNotCalledAgain) {
	const ScriptWorld w(kThrowsInTick);
	w.RunFrames(5);
	EXPECT_EQ(w.Probe().ticks, 2); // the tick that threw was its last
	EXPECT_EQ(w.Component().error, engine::scripting::ScriptError::RuntimeError);
	EXPECT_NE(w.Component().error_message.find("Tick"), std::string::npos) << w.Component().error_message;
}

TEST(ScriptLifecycle, ADisabledScriptSkipsOnDestroy) {
	const ScriptWorld w(kThrowsInTick);
	w.RunFrames(5);
	w.script.remove<engine::scripting::ScriptComponent>();
	EXPECT_EQ(w.Probe().destroyed, 0);
}

TEST(ScriptLifecycle, AHealthyScriptRunsOnDestroyWhenRemoved) {
	const ScriptWorld w(R"(
		void Tick(Entity self, float dt) { self.GetScriptProbe().ticks += 1; }
		void OnDestroy(Entity self) { self.GetScriptProbe().destroyed = 1; }
	)");
	w.RunFrames(1);
	w.script.remove<engine::scripting::ScriptComponent>();
	EXPECT_EQ(w.Probe().destroyed, 1);
}

TEST(ScriptLifecycle, AScriptThatThrowsInOnInitNeverTicks) {
	const ScriptWorld w(R"(
		void OnInit(Entity self) { self.GetScriptProbe().inits += 1; int[] none; none[3] = 1; }
		void Tick(Entity self, float dt) { self.GetScriptProbe().ticks += 1; }
	)");
	w.RunFrames(3);
	EXPECT_EQ(w.Probe().inits, 1);
	EXPECT_EQ(w.Probe().ticks, 0);
	EXPECT_EQ(w.Component().error, engine::scripting::ScriptError::RuntimeError);
}

TEST(ScriptLifecycle, AStringConstantKeepsItsQuotesAndBackslashes) {
	const ScriptWorld w(R"(
		void OnInit(Entity self) { self.GetScriptProbe().text = Quoted; }
	)");
	w.RunFrames(1);
	EXPECT_EQ(w.Component().error, engine::scripting::ScriptError::None) << w.Component().error_message;
	EXPECT_EQ(w.Probe().text, R"(say "hi" \o/)");
}

// Binds a ping handler that adds to the host's tick count; OnDestroy marks the probe.
constexpr auto kFirstScript = R"(
	Entity host;
	void Add(int amount) { host.GetScriptProbe().ticks += amount; }
	void OnInit(Entity self) { host = self; self.GetScriptProbe().inits += 1; SetPing(@Add); }
	void OnDestroy(Entity self) { self.GetScriptProbe().destroyed += 1; }
)";

constexpr auto kSecondScript = R"(
	void OnInit(Entity self) { self.GetScriptProbe().inits += 10; }
)";

TEST(ScriptLifecycle, SettingAScriptAgainReplacesItAndDestroysTheOldOne) {
	const ScriptWorld w(kFirstScript);
	w.RunFrames(1);
	w.Ping(1);
	ASSERT_EQ(w.Probe().ticks, 1);

	w.script.set<engine::scripting::ScriptComponent>({.inline_source = kSecondScript});
	w.RunFrames(1);

	EXPECT_EQ(w.Probe().destroyed, 1);
	EXPECT_EQ(w.Probe().inits, 11);
	w.Ping(1); // the first script's callback must be dead
	EXPECT_EQ(w.Probe().ticks, 1);
	w.RunFrames(2);
	EXPECT_EQ(w.Probe().destroyed, 1);
}

TEST(ScriptLifecycle, ModifyingAScriptComponentReplacesItAndDestroysTheOldOne) {
	const ScriptWorld w(kFirstScript);
	w.RunFrames(1);
	w.Ping(1);

	auto& sc = w.script.get_mut<engine::scripting::ScriptComponent>();
	sc.inline_source = kSecondScript;
	w.script.modified<engine::scripting::ScriptComponent>();
	w.RunFrames(1);

	EXPECT_EQ(w.Probe().destroyed, 1);
	EXPECT_EQ(w.Probe().inits, 11);
	w.Ping(1);
	EXPECT_EQ(w.Probe().ticks, 1);
}

TEST(ScriptLifecycle, ReplacingAFailedScriptClearsItsErrorAndRunsTheNewOnInit) {
	for (const bool by_set : {true, false}) {
		const ScriptWorld w(kThrowsInTick);
		w.RunFrames(5);
		ASSERT_EQ(w.Component().error, engine::scripting::ScriptError::RuntimeError);

		if (by_set) {
			w.script.set<engine::scripting::ScriptComponent>({.inline_source = kSecondScript});
		}
		else {
			w.script.get_mut<engine::scripting::ScriptComponent>().inline_source = kSecondScript;
			w.script.modified<engine::scripting::ScriptComponent>();
		}
		w.RunFrames(1);

		EXPECT_EQ(w.Component().error, engine::scripting::ScriptError::None) << by_set;
		EXPECT_TRUE(w.Component().error_message.empty()) << by_set;
		EXPECT_EQ(w.Probe().inits, 10) << by_set;
		EXPECT_EQ(w.Probe().destroyed, 0) << by_set; // the failed script skips OnDestroy
	}
}

TEST(ScriptLifecycle, ACopiedScriptComponentDoesNotShareItsInstance) {
	const ScriptWorld w(kFirstScript);
	w.RunFrames(1);
	const auto other_host = w.World().entity("Host2").set<ScriptProbe>({});
	const auto other = w.World().entity().child_of(other_host);
	other.set<engine::scripting::ScriptComponent>(w.Component());
	ASSERT_NE(other.get<engine::scripting::ScriptComponent>().instance.get(), nullptr);
	EXPECT_NE(other.get<engine::scripting::ScriptComponent>().instance.get(), w.Component().instance.get());

	w.script.remove<engine::scripting::ScriptComponent>();
	EXPECT_EQ(w.Probe().destroyed, 1);
	EXPECT_EQ(other_host.get<ScriptProbe>().destroyed, 0);
	w.RunFrames(1); // the copy initializes and runs on its own host
	EXPECT_EQ(other_host.get<ScriptProbe>().inits, 1);
	other.remove<engine::scripting::ScriptComponent>();
	EXPECT_EQ(other_host.get<ScriptProbe>().destroyed, 1);
}

// The stage an unthreaded system runs on, which is not the world itself.
const flecs::world_t* SystemStage(const flecs::world& world) {
	const flecs::world_t* stage = nullptr;
	world.system().run([&stage](const flecs::iter& it) { stage = it.stage().c_ptr(); }).run();
	return stage;
}

TEST(ScriptLifecycle, AGlobalFunctionCalledFromPostTickReceivesTheCallingStage) {
	const ScriptWorld w(R"(
		void PostTick(Entity self, float dt) { NoteWorld(); }
	)");
	w.RunFrames(1);
	EXPECT_NE(*w.seenWorld, w.World().c_ptr());
	EXPECT_EQ(*w.seenWorld, SystemStage(w.World()));
}

TEST(ScriptLifecycle, ACallbackRunsInTheWorldItsCallerPasses) {
	const ScriptWorld w(R"(
		void Note(int amount) { NoteWorld(); }
		void OnInit(Entity self) { SetPing(@Note); }
	)");
	w.RunFrames(1);
	w.Ping(1); // outside any system, so the caller hands over the world itself
	EXPECT_EQ(*w.seenWorld, w.World().c_ptr());
}

TEST(ScriptLifecycle, AGlobalInitializerReceivesTheWorldOfItsHost) {
	const ScriptWorld w(R"(
		bool noted = Note();
		bool Note() { NoteWorld(); return true; }
	)");
	EXPECT_EQ(w.Component().error, engine::scripting::ScriptError::None) << w.Component().error_message;
	EXPECT_NE(*w.seenWorld, nullptr);
}

TEST(ScriptLifecycle, PausingFromPostTickLandsAfterThePhase) {
	const ScriptWorld w(R"(
		void PostTick(Entity self, float dt) { PauseScene(); self.GetScriptProbe().ticks += 1; }
	)");
	w.RunFrames(1);
	EXPECT_EQ(w.Probe().ticks, 1);
	EXPECT_TRUE(w.World().has<engine::ecs::Paused>());
}

} // namespace
