// The save slot script globals, headless: WriteSave, ReadSave, HasSave, DeleteSave and ListSaves reach the world's save
// backend as the save:: functions do.

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

namespace {

constexpr float kTickDt = 1.0F / 60.0F;

// A save backend that keeps its slots in a map, shared with the test that made it.
class MemorySaveBackend final : public engine::save::ISaveBackend {
public:
	explicit MemorySaveBackend(std::map<std::string, std::string, std::less<>>& slots) : slots_(slots) {}

	void Write(const std::string_view name, const std::string_view data) override {
		slots_.insert_or_assign(std::string{name}, std::string{data});
	}
	[[nodiscard]] std::string Read(const std::string_view name) const override {
		const auto it = slots_.find(name);
		return it != slots_.end() ? it->second : std::string{};
	}
	[[nodiscard]] bool Has(const std::string_view name) const override { return slots_.contains(name); }
	void Delete(const std::string_view name) override {
		if (const auto it = slots_.find(name); it != slots_.end()) {
			slots_.erase(it);
		}
	}
	[[nodiscard]] std::vector<std::string> List() const override {
		std::vector<std::string> names;
		for (const auto& [name, data] : slots_) {
			names.push_back(name);
		}
		return names;
	}

private:
	std::map<std::string, std::string, std::less<>>& slots_;
};

// Where a test script writes what the save globals returned.
struct SaveProbe {
	std::string read;
	bool has{false};
	bool has_after_delete{true};
	std::string missing_read{"unset"};
	bool invalid_has{true};
	int count{-1};
	std::string names;
};

// A world whose saves live in `slots`, with a "Prober" entity running `source` for a few Frames.
struct ScriptWorld {
	std::unique_ptr<engine::EngineContext> ctx;

	ScriptWorld(std::map<std::string, std::string, std::less<>>& slots, const char* source) {
		ctx = std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>());
		flecs::world& world = World();
		engine::save::SetBackend(world, std::make_unique<MemorySaveBackend>(slots));
		world.import<engine::save::SaveModule>();
		world.component<SaveProbe>()
			.member("read", &SaveProbe::read)
			.member("has", &SaveProbe::has)
			.member("has_after_delete", &SaveProbe::has_after_delete)
			.member("missing_read", &SaveProbe::missing_read)
			.member("invalid_has", &SaveProbe::invalid_has)
			.member("count", &SaveProbe::count)
			.member("names", &SaveProbe::names);
		engine::scripting::RegisterComponentForScripts(world, world.component<SaveProbe>());

		const auto prober = world.entity("Prober").set<SaveProbe>({});
		world.entity().child_of(prober).set<engine::scripting::ScriptComponent>({.inline_source = source});
		for (int i = 0; i < 3; ++i) {
			engine::fixed_step::RunFrame(world, kTickDt);
		}
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }
	[[nodiscard]] const SaveProbe& Probe() const { return World().lookup("Prober").get<SaveProbe>(); }
};

} // namespace

TEST(SaveScript, AScriptWritesReadsAndDeletesASlot) {
	std::map<std::string, std::string, std::less<>> slots;
	const ScriptWorld w(slots, R"(
		void Tick(Entity self, float dt) {
			SaveProbe@ p = self.GetSaveProbe();
			WriteSave("keep", "{\"day\": 3}");
			WriteSave("gone", "x");
			p.read = ReadSave("keep");
			p.has = HasSave("gone");
			DeleteSave("gone");
			p.has_after_delete = HasSave("gone");
		}
	)");

	EXPECT_EQ(w.Probe().read, R"({"day": 3})");
	EXPECT_TRUE(w.Probe().has);
	EXPECT_FALSE(w.Probe().has_after_delete);
	EXPECT_EQ(engine::save::Read(w.World(), "keep"), R"({"day": 3})");
	EXPECT_FALSE(slots.contains("gone"));
}

TEST(SaveScript, ListSavesReturnsEverySlotSorted) {
	std::map<std::string, std::string, std::less<>> slots{{"beta", "2"}, {"alpha", "1"}};
	const ScriptWorld w(slots, R"(
		void Tick(Entity self, float dt) {
			SaveProbe@ p = self.GetSaveProbe();
			array<string>@ names = ListSaves();
			p.count = int(names.length());
			p.names = "";
			for (uint i = 0; i < names.length(); ++i) { p.names += names[i] + ";"; }
		}
	)");

	EXPECT_EQ(w.Probe().count, 2);
	EXPECT_EQ(w.Probe().names, "alpha;beta;");
}

TEST(SaveScript, AMissingSlotReadsEmptyAndAnInvalidNameIsNeverWritten) {
	std::map<std::string, std::string, std::less<>> slots;
	const ScriptWorld w(slots, R"(
		void Tick(Entity self, float dt) {
			SaveProbe@ p = self.GetSaveProbe();
			p.missing_read = ReadSave("nothing");
			WriteSave("../escape", "x");
			p.invalid_has = HasSave("../escape");
		}
	)");

	EXPECT_EQ(w.Probe().missing_read, "");
	EXPECT_FALSE(w.Probe().invalid_has);
	EXPECT_TRUE(slots.empty());
}
