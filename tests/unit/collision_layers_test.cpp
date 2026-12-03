#include <memory>
#include <sstream>
#include <string>

#include <gtest/gtest.h>
#include <spdlog/pattern_formatter.h>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <glm/glm.hpp>

#include "engine/engine.hpp"

using engine::physics::CharacterBody;
using engine::physics::CollisionLayer;
using engine::physics::LayerBit;
using engine::physics::RigidBody;
using engine::spatial::WorldTransform;

namespace {

constexpr float kTickDt = 1.0F / 60.0F;
// Far below any floor or resting body: a body that passed through the floor ends up here.
constexpr float kFellThrough = -5.0F;

// Captures what the default logger writes for one test, then restores the previous logger.
class ScopedDefaultLogger {
public:
	ScopedDefaultLogger() : previous_(spdlog::default_logger()) {
		const auto sink = std::make_shared<spdlog::sinks::ostream_sink_st>(out_);
		const auto logger = std::make_shared<spdlog::logger>("default", sink);
		logger->set_formatter(
			std::make_unique<spdlog::pattern_formatter>("[%l] %v", spdlog::pattern_time_type::local, "\n")
		);
		spdlog::set_default_logger(logger);
	}
	~ScopedDefaultLogger() { spdlog::set_default_logger(previous_); }

	ScopedDefaultLogger(const ScopedDefaultLogger&) = delete;
	ScopedDefaultLogger& operator=(const ScopedDefaultLogger&) = delete;
	ScopedDefaultLogger(ScopedDefaultLogger&&) = delete;
	ScopedDefaultLogger& operator=(ScopedDefaultLogger&&) = delete;

	[[nodiscard]] std::string Output() const { return out_.str(); }

private:
	std::shared_ptr<spdlog::logger> previous_;
	std::ostringstream out_;
};

struct LayerWorld {
	std::unique_ptr<engine::EngineContext> ctx;

	LayerWorld() {
		ctx = std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>());
		ctx->GetModuleRegistry().Import(World(), {"physics"});
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }
	[[nodiscard]] flecs::entity Get(const char* name) const { return World().lookup(name); }
	[[nodiscard]] float Height(const char* name) const { return Get(name).get<WorldTransform>().position.y; }

	void Load(const std::string& level) const { engine::level::LoadLevelFromSource(World(), level); }

	void Step(const int frames) const {
		for (int i = 0; i < frames; ++i) {
			engine::fixed_step::RunFrame(World(), kTickDt);
		}
	}
};

// A wide static floor (top face at y = 0) with the given rigid_body fields, then `entities`. `singletons` is the
// level's "singletons" object, or empty.
std::string Level(const std::string& floor_fields, const std::string& entities, const std::string& singletons = "") {
	return R"({)"
		   + (singletons.empty() ? std::string{} : R"("singletons": )" + singletons + ",")
		   + R"("entities": [
		{"name": "Floor", "components": {
			"rigid_body": {"motion_type": "static")"
		   + (floor_fields.empty() ? "" : ", " + floor_fields)
		   + R"(},
			"collision_shape": {"type": "box", "box_half_extents": [20.0, 0.25, 20.0]},
			"transform": {"position": [0.0, -0.25, 0.0]}
		}})"
		   + entities
		   + "]}";
}

// A unit dynamic box at height 3, x = `x`, with the given extra rigid_body fields.
std::string Box(const std::string& name, const float x, const std::string& fields) {
	return R"(, {"name": ")"
		   + name
		   + R"(", "components": {
		"rigid_body": {"motion_type": "dynamic")"
		   + (fields.empty() ? "" : ", " + fields)
		   + R"(},
		"collision_shape": {"type": "box", "box_half_extents": [0.5, 0.5, 0.5]},
		"transform": {"position": [)"
		   + std::to_string(x)
		   + R"(, 3.0, 0.0]}
	}})";
}

// --- The registry ---

TEST(CollisionLayers, TheFiveBuiltInLayersArePreRegisteredAtTheirBits) {
	const LayerWorld w;
	EXPECT_EQ(engine::physics::FindCollisionLayer(w.World(), "Default"), CollisionLayer::Default);
	EXPECT_EQ(engine::physics::FindCollisionLayer(w.World(), "player"), CollisionLayer::Player);
	EXPECT_EQ(engine::physics::FindCollisionLayer(w.World(), "Enemy"), CollisionLayer::Enemy);
	EXPECT_EQ(engine::physics::FindCollisionLayer(w.World(), "obstacle"), CollisionLayer::Obstacle);
	EXPECT_EQ(engine::physics::FindCollisionLayer(w.World(), "TRIGGER"), CollisionLayer::Trigger);
	EXPECT_EQ(engine::physics::FindCollisionLayer(w.World(), "Pickup"), std::nullopt);
}

TEST(CollisionLayers, AGameLayerTakesTheNextBitAndRegisteringItAgainReturnsTheSameLayer) {
	const LayerWorld w;
	const auto pickup = engine::physics::RegisterCollisionLayer(w.World(), "Pickup");
	ASSERT_TRUE(pickup.has_value()) << pickup.error();
	EXPECT_EQ(static_cast<int>(*pickup), 5);
	EXPECT_EQ(engine::physics::RegisterCollisionLayer(w.World(), "pickup"), pickup);
	EXPECT_EQ(engine::physics::RegisterCollisionLayer(w.World(), "Enemy"), CollisionLayer::Enemy);
	EXPECT_EQ(engine::physics::FindCollisionLayer(w.World(), "PICKUP"), pickup);
}

TEST(CollisionLayers, RegisteringPastThe32LayerCapFailsAndNamesTheLayer) {
	const LayerWorld w;
	for (int i = 5; i < 32; ++i) {
		ASSERT_TRUE(engine::physics::RegisterCollisionLayer(w.World(), "Layer" + std::to_string(i)).has_value());
	}
	const ScopedDefaultLogger log;
	const auto overflow = engine::physics::RegisterCollisionLayer(w.World(), "OneTooMany");
	ASSERT_FALSE(overflow.has_value());
	EXPECT_NE(overflow.error().find("OneTooMany"), std::string::npos) << overflow.error();
	EXPECT_NE(overflow.error().find("32"), std::string::npos) << overflow.error();
	EXPECT_NE(log.Output().find("OneTooMany"), std::string::npos) << log.Output();
	EXPECT_EQ(engine::physics::FindCollisionLayer(w.World(), "OneTooMany"), std::nullopt);
}

TEST(CollisionLayers, ANameMustBeAnIdentifier) {
	const LayerWorld w;
	const ScopedDefaultLogger log;
	EXPECT_FALSE(engine::physics::RegisterCollisionLayer(w.World(), "").has_value());
	EXPECT_FALSE(engine::physics::RegisterCollisionLayer(w.World(), "two words").has_value());
	EXPECT_FALSE(engine::physics::RegisterCollisionLayer(w.World(), "9lives").has_value());
	EXPECT_TRUE(engine::physics::RegisterCollisionLayer(w.World(), "Water_2").has_value());
}

// --- Collisions on a game layer ---

TEST(CollisionLayers, ABodyOnAGameLayerCollidesAccordingToMasks) {
	const LayerWorld w;
	const auto pickup = engine::physics::RegisterCollisionLayer(w.World(), "Pickup");
	ASSERT_TRUE(pickup.has_value());
	// The floor collides with every layer except Pickup.
	const uint32_t floor_mask = ~LayerBit(*pickup);
	w.Load(Level(
		R"("collision_mask": )" + std::to_string(floor_mask),
		Box("Coin", 0.0F, R"("layer": "Pickup")") + Box("Crate", 3.0F, "")
	));
	w.Step(180);
	EXPECT_LT(w.Height("Coin"), kFellThrough);
	EXPECT_NEAR(w.Height("Crate"), 0.5F, 0.05F);
	EXPECT_EQ(w.Get("Coin").get<RigidBody>().layer, *pickup);
}

TEST(CollisionLayers, LevelJsonRegistersLayersAndNamesThemInLayersAndMasks) {
	const LayerWorld w;
	w.Load(Level(
		R"("collision_mask": ["Default", "Water"])",
		Box("Coin", 0.0F, R"("layer": "Pickup")") + Box("Raft", 3.0F, R"("layer": "Water")"),
		R"({"collision_layers": ["Pickup", "Water"]})"
	));
	w.Step(180);
	EXPECT_LT(w.Height("Coin"), kFellThrough);
	EXPECT_NEAR(w.Height("Raft"), 0.5F, 0.05F);
	EXPECT_EQ(w.Get("Raft").get<RigidBody>().layer, engine::physics::FindCollisionLayer(w.World(), "Water"));
}

TEST(CollisionLayers, BuiltInNamesStillLoadInEitherCase) {
	const LayerWorld w;
	w.Load(Level(
		R"("layer": "obstacle", "collision_mask": ["default", "Enemy"])",
		Box("Low", 0.0F, R"("layer": "enemy")") + Box("Caps", 3.0F, R"("layer": "Enemy")")
	));
	EXPECT_EQ(w.Get("Floor").get<RigidBody>().layer, CollisionLayer::Obstacle);
	EXPECT_EQ(
		w.Get("Floor").get<RigidBody>().collision_mask,
		LayerBit(CollisionLayer::Default) | LayerBit(CollisionLayer::Enemy)
	);
	EXPECT_EQ(w.Get("Low").get<RigidBody>().layer, CollisionLayer::Enemy);
	EXPECT_EQ(w.Get("Caps").get<RigidBody>().layer, CollisionLayer::Enemy);
}

TEST(CollisionLayers, AnUnknownLayerNameInALevelIsAnErrorThatNamesIt) {
	const LayerWorld w;
	const ScopedDefaultLogger log;
	w.Load(Level(R"("collision_mask": ["Default", "Lava"])", Box("Coin", 0.0F, R"("layer": "Pickup")")));
	EXPECT_NE(log.Output().find("[error]"), std::string::npos) << log.Output();
	EXPECT_NE(log.Output().find("'Pickup'"), std::string::npos) << log.Output();
	EXPECT_NE(log.Output().find("'Lava'"), std::string::npos) << log.Output();
	// The body keeps its default layer, and the mask drops the unknown name.
	EXPECT_EQ(w.Get("Coin").get<RigidBody>().layer, CollisionLayer::Default);
	EXPECT_EQ(w.Get("Floor").get<RigidBody>().collision_mask, LayerBit(CollisionLayer::Default));
}

TEST(CollisionLayers, ACharacterTakesAGameLayerByName) {
	const LayerWorld w;
	w.Load(Level(
		"",
		R"(, {"name": "Diver", "components": {
			"character_body": {"layer": "Swimmer"},
			"collision_shape": {"type": "capsule", "capsule_radius": 0.5, "capsule_height": 1.0, "offset": [0, 1, 0]},
			"transform": {"position": [0, 0, 0]}
		}})",
		R"({"collision_layers": ["Swimmer"]})"
	));
	EXPECT_EQ(w.Get("Diver").get<CharacterBody>().layer, engine::physics::FindCollisionLayer(w.World(), "Swimmer"));
}

// --- Queries, reflection, scripts ---

TEST(CollisionLayers, RaycastsHitGameLayersByDefaultAndFilterOnThem) {
	const LayerWorld w;
	w.Load(Level("", Box("Coin", 0.0F, R"("layer": "Pickup")"), R"({"collision_layers": ["Pickup"]})"));
	const engine::physics::Ray down{.origin = {0.0F, 10.0F, 0.0F}, .direction = {0.0F, -1.0F, 0.0F}};
	const auto hit = engine::physics::Raycast(w.World(), down);
	ASSERT_TRUE(hit.has_value());
	EXPECT_EQ(hit->entity, w.Get("Coin").id());

	const auto pickup = engine::physics::FindCollisionLayer(w.World(), "Pickup");
	ASSERT_TRUE(pickup.has_value());
	const auto past = engine::physics::Raycast(w.World(), down, {.layer_mask = ~LayerBit(*pickup)});
	ASSERT_TRUE(past.has_value());
	EXPECT_EQ(past->entity, w.Get("Floor").id());
}

TEST(CollisionLayers, AGameLayerSerializesByName) {
	const LayerWorld w;
	w.Load(Level("", Box("Coin", 0.0F, R"("layer": "Pickup")"), R"({"collision_layers": ["Pickup"]})"));
	const std::string json = w.Get("Coin").to_json().c_str();
	EXPECT_NE(json.find(R"("layer":"Pickup")"), std::string::npos) << json;
}

// Where a test script writes what it looked up.
struct LayerProbe {
	int pickup{-1};
	int enemy{-1};
	int unknown{-1};
	uint32_t mask{0};
	uint32_t unknown_bit{1};
};

TEST(CollisionLayers, ScriptsLookUpLayersAndBitsByName) {
	const LayerWorld w;
	flecs::world& world = w.World();
	world.component<LayerProbe>()
		.member("pickup", &LayerProbe::pickup)
		.member("enemy", &LayerProbe::enemy)
		.member("unknown", &LayerProbe::unknown)
		.member("mask", &LayerProbe::mask)
		.member("unknown_bit", &LayerProbe::unknown_bit);
	engine::scripting::RegisterComponentForScripts(world, world.component<LayerProbe>());
	ASSERT_TRUE(engine::physics::RegisterCollisionLayer(world, "Pickup").has_value());

	const ScopedDefaultLogger log;
	const auto prober = world.entity("Prober").set<LayerProbe>({});
	world.entity().child_of(prober).set<engine::scripting::ScriptComponent>({.inline_source = R"(
		void Tick(Entity self, float dt) {
			LayerProbe@ p = self.GetLayerProbe();
			p.pickup = CollisionLayerIndex("Pickup");
			p.enemy = CollisionLayerIndex("enemy");
			p.unknown = CollisionLayerIndex("Lava");
			p.mask = CollisionLayerBit("Pickup") | CollisionLayerBit("Default");
			p.unknown_bit = CollisionLayerBit("Lava");
		}
	)"});
	engine::fixed_step::RunFrame(world, kTickDt);

	const auto& probe = world.lookup("Prober").get<LayerProbe>();
	EXPECT_EQ(probe.pickup, 5);
	EXPECT_EQ(probe.enemy, static_cast<int>(CollisionLayer::Enemy));
	EXPECT_EQ(probe.unknown, -1);
	EXPECT_EQ(probe.mask, (1U << 5U) | 1U);
	EXPECT_EQ(probe.unknown_bit, 0U);
	EXPECT_NE(log.Output().find("'Lava'"), std::string::npos) << log.Output();
}

} // namespace
