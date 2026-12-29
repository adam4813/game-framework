#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "engine/engine.hpp"
#include "engine/render/draw_tracker.hpp"
#include "engine_world.hpp"

// What the DrawTracker calls added, moved and removed, over hand-built Frames and over ones extracted from a world.
namespace {

using namespace engine::render;
using engine::assets::AssetType;
using engine::spatial::Transform;

constexpr flecs::entity_t kTexture = 500;
constexpr flecs::entity_t kMesh = 600;
constexpr flecs::entity_t kWavingShader = 700;
constexpr flecs::entity_t kPlainShader = 701;

// A Frame's changes by entity, each list as "entity" or "entity@old x".
struct Seen {
	std::vector<std::string> added;
	std::vector<std::string> moved;
	std::vector<std::string> removed;
	bool operator==(const Seen&) const = default;
};
void PrintTo(const Seen& seen, std::ostream* out) {
	*out
		<< "added "
		<< testing::PrintToString(seen.added)
		<< ", moved "
		<< testing::PrintToString(seen.moved)
		<< ", removed "
		<< testing::PrintToString(seen.removed);
}

std::string At(const flecs::entity_t entity, const DrawBounds& old) {
	return std::to_string(entity) + "@" + std::to_string(static_cast<int>(old.center.x));
}

const Seen kNothing;

struct Tracked {
	DrawTracker tracker;

	const DrawChanges& Diff(const RenderFrame& frame) {
		return tracker.Diff(frame, [](const flecs::entity_t shader) { return shader == kWavingShader; });
	}
	Seen See(const RenderFrame& frame) {
		const DrawChanges& changes = Diff(frame);
		Seen seen;
		for (const uint32_t draw : changes.added) {
			seen.added.push_back(std::to_string(frame.draws[draw].entity));
		}
		for (const auto& moved : changes.moved) {
			seen.moved.push_back(At(frame.draws[moved.draw].entity, moved.old_bounds));
		}
		for (const auto& removed : changes.removed) {
			seen.removed.push_back(At(removed.entity, removed.old_bounds));
		}
		return seen;
	}
};

DrawItem Box(const flecs::entity_t entity, const float x, const uint32_t material = 0) {
	return {
		.shape = DrawShape::Cube,
		.shape_size = glm::vec3{1.0F},
		.material = material,
		.transform = glm::translate(glm::mat4{1.0F}, {x, 0.0F, 0.0F}),
		.bounds = {.center = {x, 0.0F, 0.0F}, .radius = 1.0F},
		.flags = draw_flags::kCastsShadow,
		.entity = entity,
	};
}

// Entities 1, 2 and 3 at x = 1, 2 and 3.
RenderFrame ThreeBoxes() {
	RenderFrame frame;
	frame.materials = {{}};
	frame.draws = {Box(1, 1.0F), Box(2, 2.0F), Box(3, 3.0F)};
	return frame;
}

TEST(DrawTracker, TheFirstFrameIsAllNewAndAStillOneHasNoChanges) {
	Tracked t;
	const RenderFrame frame = ThreeBoxes();
	EXPECT_EQ(t.See(frame), (Seen{.added = {"1", "2", "3"}, .moved = {}, .removed = {}}));
	EXPECT_TRUE(Tracked{}.Diff(frame).everything);
	EXPECT_EQ(t.See(frame), kNothing);
	EXPECT_FALSE(t.Diff(frame).everything);
}

TEST(DrawTracker, WhatCameWentAndMovedIsToldWithItsOldBounds) {
	Tracked t;
	RenderFrame frame = ThreeBoxes();
	t.Diff(frame);
	frame.draws = {Box(4, 4.0F), Box(1, 1.0F), Box(3, 30.0F)};
	EXPECT_EQ(t.See(frame), (Seen{.added = {"4"}, .moved = {"3@3"}, .removed = {"2@2"}}));
	EXPECT_EQ(t.See(frame), kNothing);
}

TEST(DrawTracker, AnotherOrderChangesNothing) {
	Tracked t;
	RenderFrame frame = ThreeBoxes();
	t.Diff(frame);
	std::ranges::reverse(frame.draws);
	EXPECT_EQ(t.See(frame), kNothing);
	EXPECT_EQ(t.See(frame), kNothing);
}

// The new entity's material comes first in the Frame's list, so every other index shifts.
TEST(DrawTracker, AMaterialsPlaceInTheListIsNoChange) {
	Tracked t;
	RenderFrame frame = ThreeBoxes();
	frame.materials = {{.fields = {.alpha_cutoff = 0.5F}, .albedo = kTexture}};
	t.Diff(frame);
	frame.materials.insert(frame.materials.begin(), RenderMaterial{});
	for (DrawItem& item : frame.draws) {
		item.material = 1;
	}
	frame.draws.insert(frame.draws.begin(), Box(4, 4.0F));
	EXPECT_EQ(t.See(frame), (Seen{.added = {"4"}, .moved = {}, .removed = {}}));
}

TEST(DrawTracker, ARecycledIdIsAnotherEntity) {
	Tracked t;
	RenderFrame frame = ThreeBoxes();
	t.Diff(frame);
	constexpr flecs::entity_t kNextGeneration = (flecs::entity_t{1} << 32U) | 2U;
	frame.draws[1].entity = kNextGeneration;
	EXPECT_EQ(t.See(frame), (Seen{.added = {std::to_string(kNextGeneration)}, .moved = {}, .removed = {"2@2"}}));
}

// The Frame's draws hold no key to tell these apart, so they count as new each time, and as gone the next.
TEST(DrawTracker, DrawsThatShareAnEntityAreDrawnAgainEachFrame) {
	Tracked t;
	RenderFrame frame = ThreeBoxes();
	frame.draws[2].entity = 2;
	t.Diff(frame);
	EXPECT_EQ(t.See(frame), (Seen{.added = {"2"}, .moved = {}, .removed = {"2@3"}}));
	frame.draws.pop_back();
	EXPECT_EQ(t.See(frame), (Seen{.added = {}, .moved = {}, .removed = {"2@3"}}));
	EXPECT_EQ(t.See(frame), kNothing);
}

TEST(DrawTracker, OnlyCastersCount) {
	Tracked t;
	RenderFrame frame = ThreeBoxes();
	t.Diff(frame);
	frame.draws[1].flags = 0;
	EXPECT_EQ(t.See(frame), (Seen{.added = {}, .moved = {}, .removed = {"2@2"}}));
	frame.draws[1] = Box(2, 20.0F);
	frame.draws[1].flags = 0;
	EXPECT_EQ(t.See(frame), kNothing);
	frame.draws[1] = Box(2, 20.0F);
	EXPECT_EQ(t.See(frame), (Seen{.added = {"2"}, .moved = {}, .removed = {}}));
}

TEST(DrawTracker, InvalidateAllCallsEverythingNew) {
	Tracked t;
	const RenderFrame frame = ThreeBoxes();
	t.Diff(frame);
	t.tracker.InvalidateAll();
	EXPECT_EQ(t.See(frame), (Seen{.added = {"1", "2", "3"}, .moved = {}, .removed = {}}));
	t.tracker.InvalidateAll();
	EXPECT_TRUE(t.Diff(frame).everything);
}

// Each edit of the one caster that changes its shadow, and each that doesn't.
TEST(DrawTracker, WhatShapesTheShadowCountsAndNothingElse) {
	engine::assets::ImageData image{.width = 2, .height = 2, .version = 1};
	engine::assets::ImageData smooth = image;
	smooth.sampler.filter = engine::assets::TextureFilter::Linear;
	RenderFrame base;
	base.materials = {
		{.albedo = kTexture},
		{.fields = {.alpha_cutoff = 0.5F}, .albedo = kTexture},
		{.fields = {.alpha_cutoff = 0.5F}, .albedo = kTexture, .surface_shader = kPlainShader, .param_count = 1},
	};
	base.surface_params = {glm::vec4{1.0F}};
	base.skins = {{.entity = 1, .mesh = kMesh, .pose_version = 3}};
	base.assets = {
		{.id = kTexture, .kind = AssetType::Texture, .version = 1, .data = &image},
		{.id = kMesh, .kind = AssetType::Mesh, .version = 1},
	};
	base.draws = {Box(1, 1.0F)};
	base.draws[0].shape = DrawShape::Mesh;
	base.draws[0].mesh = kMesh;
	base.draws[0].extra = 0;

	enum Drawn : uint32_t { Solid, Cutout, Custom };
	struct Case {
		const char* name;
		Drawn material;
		bool moves;
		void (*edit)(RenderFrame& frame);
	};
	static const engine::assets::ImageData* smoothed = nullptr;
	smoothed = &smooth;
	const std::vector<Case> cases{
		{"a hair's turn", Solid, true, [](RenderFrame& f) { f.draws[0].transform[0][1] = 1e-7F; }},
		{"another size", Solid, true, [](RenderFrame& f) { f.draws[0].shape_size.y = 2.0F; }},
		{"another mesh", Solid, true, [](RenderFrame& f) { f.draws[0].mesh = kMesh + 1; }},
		{"the mesh's new version", Solid, true, [](RenderFrame& f) { f.assets[1].version = 2; }},
		{"the mesh gone from the list", Solid, true, [](RenderFrame& f) { f.assets.pop_back(); }},
		{"the next pose", Solid, true, [](RenderFrame& f) { f.skins[0].pose_version = 4; }},
		{"no pose", Solid, true, [](RenderFrame& f) { f.draws[0].extra = kNoExtra; }},
		{"both faces", Solid, true, [](RenderFrame& f) { f.materials[0].fields.double_sided = true; }},
		{"a cutoff", Solid, true, [](RenderFrame& f) { f.materials[0].fields.alpha_cutoff = 0.1F; }},
		{"a shader", Solid, true, [](RenderFrame& f) { f.materials[0].surface_shader = kPlainShader; }},
		{"a solid's color", Solid, false, [](RenderFrame& f) { f.materials[0].fields.color = {.r = 9}; }},
		{"a solid's texture", Solid, false, [](RenderFrame& f) { f.materials[0].albedo = 0; }},
		{"a solid's texture's version", Solid, false, [](RenderFrame& f) { f.assets[0].version = 2; }},
		{"a cutout's cutoff", Cutout, true, [](RenderFrame& f) { f.materials[1].fields.alpha_cutoff = 0.6F; }},
		{"a cutout's texture", Cutout, true, [](RenderFrame& f) { f.materials[1].albedo = 0; }},
		{"a cutout's texture's version", Cutout, true, [](RenderFrame& f) { f.assets[0].version = 2; }},
		{"a cutout's sampler", Cutout, true, [](RenderFrame& f) { f.assets[0].data = smoothed; }},
		{"a cutout's color", Cutout, false, [](RenderFrame& f) { f.materials[1].fields.color = {.r = 9}; }},
		{"a shader's color", Custom, true, [](RenderFrame& f) { f.materials[2].fields.color = {.r = 9}; }},
		{"a shader's param", Custom, true, [](RenderFrame& f) { f.surface_params[0].y = 2.0F; }},
		{"a shader's flag", Custom, true, [](RenderFrame& f) { f.materials[2].own_flags = 1; }},
		{"a shader's texture", Custom, true, [](RenderFrame& f) { f.materials[2].textures[0] = kTexture; }},
	};
	for (const Case& c : cases) {
		SCOPED_TRACE(c.name);
		Tracked t;
		RenderFrame frame = base;
		frame.draws[0].material = c.material;
		t.Diff(frame);
		ASSERT_EQ(t.See(frame), kNothing);
		c.edit(frame);
		EXPECT_EQ(t.See(frame), (c.moves ? Seen{.added = {}, .moved = {"1@1"}, .removed = {}} : kNothing));
		EXPECT_EQ(t.See(frame), kNothing);
	}
}

// What a model part draws with is its entity's material over its own.
TEST(DrawTracker, APartsOwnMaterialCounts) {
	Tracked t;
	RenderFrame frame = ThreeBoxes();
	frame.materials.push_back({.fields = {.alpha_cutoff = 0.5F}, .albedo = kTexture});
	frame.draws[1].part_material = 1;
	t.Diff(frame);
	frame.materials[1].albedo = kTexture + 1;
	EXPECT_EQ(t.See(frame), (Seen{.added = {}, .moved = {"2@2"}, .removed = {}}));
	frame.materials[0].albedo = kTexture + 1; // what it already drew with
	EXPECT_EQ(t.See(frame), kNothing);
}

TEST(DrawTracker, AShaderThatMovesVerticesAlwaysMoves) {
	Tracked t;
	RenderFrame frame = ThreeBoxes();
	frame.materials.push_back({.surface_shader = kWavingShader});
	frame.draws[1].material = 1;
	t.Diff(frame);
	for (int i = 0; i < 2; ++i) {
		EXPECT_EQ(t.See(frame), (Seen{.added = {}, .moved = {"2@2"}, .removed = {}}));
	}
}

// --- Over a world ----------------------------------------------------------------------------------------------------

struct WorldChanges {
	size_t added;
	size_t moved;
	size_t removed;
	bool operator==(const WorldChanges&) const = default;
};
void PrintTo(const WorldChanges& c, std::ostream* out) {
	*out << c.added << " added, " << c.moved << " moved, " << c.removed << " removed";
}

struct TrackedWorld : test_support::EngineWorld, Tracked {
	explicit TrackedWorld(const Setup& setup = {}) : EngineWorld(".", setup) {}

	// Runs a Frame and compares it with the last one.
	WorldChanges Next() {
		Step();
		const DrawChanges& changes = Diff(World().get<RenderFrame>());
		return {changes.added.size(), changes.moved.size(), changes.removed.size()};
	}
	[[nodiscard]] flecs::entity Cube(const glm::vec3 position) const {
		return World()
			.entity()
			.set<Transform>({.position = position})
			.set<CubePrimitive>({})
			.set<engine::assets::Material>({});
	}
};

constexpr WorldChanges kStill{0, 0, 0};

TEST(TrackedExtraction, AFallingBodyMovesAndASleepingOneDoesNot) {
	TrackedWorld w{[](engine::EngineContext& ctx) { ctx.GetModuleRegistry().Import(*ctx.GetWorld(), {"physics"}); }};
	using namespace engine::physics;
	const auto body = [&](const glm::vec3 position, const MotionType motion) {
		return w.Cube(position)
			.set<CollisionShape>({.type = ShapeType::Box, .box_half_extents = glm::vec3{0.5F}})
			.set<RigidBody>({.motion_type = motion});
	};
	body({0.0F, 0.0F, 0.0F}, MotionType::Static);
	const auto falling = body({0.0F, 1.2F, 0.0F}, MotionType::Dynamic);
	w.Step(3);
	w.Next();
	EXPECT_EQ(w.Next(), (WorldChanges{0, 1, 0}));

	w.StepSeconds(5.0F); // it lands and falls asleep
	EXPECT_NEAR(falling.get<engine::spatial::WorldTransform>().position.y, 1.0F, 0.1F);
	w.Next();
	for (int frame = 0; frame < 10; ++frame) {
		EXPECT_EQ(w.Next(), kStill);
	}
}

TEST(TrackedExtraction, HidingAndShowingSwappingAMeshAndInsertingAnEntity) {
	TrackedWorld w;
	const auto cube = w.Cube({0, 0, 0});
	const auto other = w.Cube({3, 0, 0});
	const auto mesh = [&](const float size) {
		return engine::assets::CreateMesh(
			w.World(),
			{.positions = {{0, 0, 0}, {size, 0, 0}, {0, size, 0}}, .indices = {0, 1, 2}}
		);
	};
	const auto model = w.World().entity().set<Transform>({}).set<engine::assets::Material>({}).add<UseMesh>(mesh(1.0F));
	w.Next();
	EXPECT_EQ(w.Next(), kStill);

	cube.add<Hidden>();
	EXPECT_EQ(w.Next(), (WorldChanges{0, 0, 1}));
	cube.remove<Hidden>();
	EXPECT_EQ(w.Next(), (WorldChanges{1, 0, 0}));
	model.add<UseMesh>(mesh(2.0F));
	EXPECT_EQ(w.Next(), (WorldChanges{0, 1, 0}));
	other.destruct();
	EXPECT_EQ(w.Next(), (WorldChanges{0, 0, 1}));
	std::ignore = w.Cube({5, 0, 0}); // may take the destroyed one's id
	EXPECT_EQ(w.Next(), (WorldChanges{1, 0, 0}));
	EXPECT_EQ(w.Next(), kStill);
}

} // namespace
