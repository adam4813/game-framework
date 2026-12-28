#include <gtest/gtest.h>

#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "engine/render/render_passes.hpp"

// The Renderer's CPU half over a hand-built RenderFrame, with no world and no GPU.
namespace {

using namespace engine::render;

// A camera at the origin looking down -Z, 90 degrees high, square.
const glm::mat4 kView = glm::lookAt(glm::vec3{0.0F}, {0.0F, 0.0F, -1.0F}, {0.0F, 1.0F, 0.0F});
const glm::mat4 kProj = glm::perspective(glm::radians(90.0F), 1.0F, 0.1F, 100.0F);

Frustum ViewFrustum() {
	Frustum frustum;
	frustum.FromViewProj(kProj * kView);
	return frustum;
}

// An item at `position` with a bounding sphere of radius 1.
DrawItem Item(const glm::vec3 position, const DrawShape shape = DrawShape::Cube, const uint32_t flags = 0) {
	return {
		.shape = shape,
		.transform = glm::translate(glm::mat4(1.0F), position),
		.bounds = {.center = position, .radius = 1.0F},
		.flags = flags,
	};
}

DrawItem ModelPart(const glm::vec3 position, const flecs::entity_t mesh, const uint32_t flags = 0) {
	DrawItem item = Item(position, DrawShape::Mesh, flags);
	item.mesh = mesh;
	return item;
}

DrawPasses Split(const RenderFrame& frame) {
	DrawPasses passes;
	SplitDrawPasses(frame, ViewFrustum(), glm::vec3{0.0F}, passes);
	return passes;
}

constexpr flecs::entity_t kModel = 500;
constexpr flecs::entity_t kRuntimeMesh = 600;
const engine::assets::MeshData kRuntimeMeshData{};

// ── View ────────────────────────────────────────────────────────────────────────────────────────

TEST(DrawProjection, APerspectiveViewIsDrawnBetweenTheClipPlanes) {
	const View view{.view = kView, .proj = glm::perspective(glm::radians(60.0F), 16.0F / 9.0F, 0.1F, 100.0F)};
	const glm::mat4 expected = glm::perspective(glm::radians(60.0F), 16.0F / 9.0F, kClipNear, kClipFar);
	const glm::mat4 drawn = DrawProjection(view);
	for (int c = 0; c < 4; ++c) {
		for (int r = 0; r < 4; ++r) {
			EXPECT_NEAR(drawn[c][r], expected[c][r], 1e-4F) << c << "," << r;
		}
	}
}

TEST(DrawProjection, AnOrthographicViewKeepsItsSizeBetweenTheClipPlanes) {
	const View view{
		.view = kView,
		.proj = glm::ortho(-16.0F, 16.0F, -9.0F, 9.0F, 0.1F, 100.0F),
		.projection = Projection::Orthographic,
	};
	const glm::mat4 expected = glm::ortho(-16.0F, 16.0F, -9.0F, 9.0F, kClipNear, kClipFar);
	const glm::mat4 drawn = DrawProjection(view);
	for (int c = 0; c < 4; ++c) {
		for (int r = 0; r < 4; ++r) {
			EXPECT_NEAR(drawn[c][r], expected[c][r], 1e-5F) << c << "," << r;
		}
	}
}

// Where `projection` puts a point `depth` in front of the eye (on the view axis, and off it at (x, y)): NDC.
glm::vec3 Ndc(const glm::mat4& projection, const float depth, const glm::vec2 xy = glm::vec2(0.0F)) {
	const glm::vec4 clip = projection * glm::vec4(xy, -depth, 1.0F);
	return glm::vec3(clip) / clip.w;
}

TEST(ReversedZProjection, NearIsDepthOneAndFarIsDepthZero) {
	const View perspective{.view = kView, .proj = kProj};
	const View orthographic{
		.view = kView,
		.proj = glm::ortho(-16.0F, 16.0F, -9.0F, 9.0F, 0.1F, 100.0F),
		.projection = Projection::Orthographic,
	};
	for (const View& view : {perspective, orthographic}) {
		const glm::mat4 projection = ReversedZProjection(view);

		EXPECT_NEAR(Ndc(projection, kClipNear).z, 1.0F, 1e-5F);
		EXPECT_NEAR(Ndc(projection, kClipFar).z, 0.0F, 1e-5F);
		// Nearer is deeper all the way out.
		float last = 1.0F;
		for (const float depth : {0.5F, 1.0F, 10.0F, 100.0F, 999.0F}) {
			const float z = Ndc(projection, depth).z;
			EXPECT_LT(z, last) << depth;
			last = z;
		}
	}
}

TEST(ReversedZProjection, PointsLandWhereTheDrawProjectionPutsThem) {
	const View view{.view = kView, .proj = glm::perspective(glm::radians(60.0F), 16.0F / 9.0F, 0.1F, 100.0F)};
	for (const glm::vec2 xy : {glm::vec2(0.0F), glm::vec2(1.0F, -2.0F), glm::vec2(-3.0F, 0.5F)}) {
		const glm::vec3 reversed = Ndc(ReversedZProjection(view), 5.0F, xy);
		const glm::vec3 drawn = Ndc(DrawProjection(view), 5.0F, xy);

		EXPECT_NEAR(reversed.x, drawn.x, 1e-5F);
		EXPECT_NEAR(reversed.y, drawn.y, 1e-5F);
	}
}

TEST(EyeOf, TheEyeIsWhereTheViewLooksFrom) {
	const View view{.view = glm::lookAt(glm::vec3{1.0F, 2.0F, 3.0F}, {1.0F, 2.0F, -7.0F}, {0.0F, 1.0F, 0.0F})};
	const ViewEye eye = EyeOf(view);
	EXPECT_NEAR(glm::distance(eye.position, {1.0F, 2.0F, 3.0F}), 0.0F, 1e-5F);
	EXPECT_NEAR(glm::distance(eye.forward, {0.0F, 0.0F, -1.0F}), 0.0F, 1e-5F);
}

// ── Lights ──────────────────────────────────────────────────────────────────────────────────────

TEST(MainDirectionalLight, TheFirstDirectionalLightWins) {
	const std::vector<RenderLight> lights{
		{.kind = LightKind::Point, .id = 1},
		{.kind = LightKind::Directional, .id = 2, .intensity = 0.5F},
		{.kind = LightKind::Directional, .id = 3, .intensity = 2.0F},
	};
	EXPECT_EQ(MainDirectionalLight(lights).id, 2U);
}

TEST(MainDirectionalLight, WithNoneTheDefaultSunShines) {
	const std::vector<RenderLight> lights{{.kind = LightKind::Point, .id = 1}};
	const RenderLight sun = MainDirectionalLight(lights);
	EXPECT_EQ(sun.kind, LightKind::Directional);
	EXPECT_EQ(sun.direction, glm::vec3(-0.5F, -1.0F, -0.35F));
	EXPECT_FLOAT_EQ(sun.intensity, 1.0F);
	EXPECT_TRUE(sun.casts_shadows);
}

// ── Passes ──────────────────────────────────────────────────────────────────────────────────────

TEST(DrawPasses, ShapesAndModelPartsGoToTheBatch) {
	RenderFrame frame;
	frame.draws = {Item({0, 0, -5}), ModelPart({0, 0, -6}, kModel), Item({1, 0, -5}, DrawShape::Capsule)};
	const DrawPasses passes = Split(frame);
	EXPECT_EQ(passes.batched, (std::vector<uint32_t>{0, 1, 2}));
	EXPECT_TRUE(passes.direct.empty());
	EXPECT_TRUE(passes.translucent.empty());
}

TEST(DrawPasses, AnItemTheViewCantSeeIsCulled) {
	RenderFrame frame;
	frame.draws = {Item({0, 0, 5}), Item({0, 0, -5}), Item({50, 0, -5})};
	const DrawPasses passes = Split(frame);
	EXPECT_EQ(passes.batched, std::vector<uint32_t>{1});
	EXPECT_EQ(passes.culled, 2);
}

TEST(DrawPasses, AnItemReachingIntoTheViewIsKept) {
	RenderFrame frame;
	// Centered just past the right edge (x = 5 at depth 5), its bounds reach back in.
	frame.draws = {Item({5.5F, 0, -5})};
	EXPECT_EQ(Split(frame).batched, std::vector<uint32_t>{0});
}

// A skins entry raylib poses: it names an animation set.
const engine::render::SkinPose kAnimatedSkin{.animation_set = 7};

TEST(DrawPasses, ASkinnedPartIsNeverCulled) {
	RenderFrame frame;
	frame.skins = {kAnimatedSkin};
	DrawItem skinned = ModelPart({0, 0, 50}, kModel);
	skinned.extra = 0;
	frame.draws = {skinned};
	const DrawPasses passes = Split(frame);
	EXPECT_EQ(passes.direct, std::vector<uint32_t>{0});
	EXPECT_EQ(passes.culled, 0);
}

TEST(DrawPasses, ASkinPosedOnlyOnTheCpuIsCulledAndBatchedLikeARigidPart) {
	RenderFrame frame;
	frame.skins = {{.joint_count = 2, .pose_version = 1}}; // no animation set: raylib draws it unposed
	DrawItem behind = ModelPart({0, 0, 50}, kModel);
	behind.extra = 0;
	DrawItem seen = ModelPart({0, 0, -5}, kModel);
	seen.extra = 0;
	frame.draws = {behind, seen};
	const DrawPasses passes = Split(frame);
	EXPECT_EQ(passes.culled, 1);
	EXPECT_EQ(passes.batched, std::vector<uint32_t>{1});
}

TEST(DrawPasses, DirectDrawsGoWireframeModelsThenSkinnedThenRuntimeMeshes) {
	RenderFrame frame;
	frame.assets = {{.id = kRuntimeMesh, .kind = engine::assets::AssetType::Mesh, .data = &kRuntimeMeshData}};
	frame.skins = {kAnimatedSkin};
	DrawItem skinned = ModelPart({0, 0, -5}, kModel);
	skinned.extra = 0;
	frame.draws = {
		ModelPart({0, 0, -5}, kRuntimeMesh),
		skinned,
		ModelPart({0, 0, -5}, kModel, draw_flags::kWireframe),
		ModelPart({0, 0, -5}, kModel),
	};
	const DrawPasses passes = Split(frame);
	EXPECT_EQ(passes.direct, (std::vector<uint32_t>{2, 1, 0}));
	EXPECT_EQ(passes.batched, std::vector<uint32_t>{3});
}

TEST(DrawPasses, TranslucentItemsDrawFarthestFirst) {
	RenderFrame frame;
	frame.draws = {
		Item({0, 0, -3}, DrawShape::Cube, draw_flags::kTranslucent),
		Item({0, 0, -9}, DrawShape::Sphere, draw_flags::kTranslucent),
		ModelPart({0, 0, -6}, kModel, draw_flags::kTranslucent),
		Item({0, 0, -4}),
	};
	const DrawPasses passes = Split(frame);
	EXPECT_EQ(passes.translucent, (std::vector<uint32_t>{1, 2, 0}));
	EXPECT_EQ(passes.batched, std::vector<uint32_t>{3});
}

TEST(DrawPasses, DistanceIsMeasuredInEveryAxisFromTheEye) {
	RenderFrame frame;
	frame.draws = {
		Item({0, 0, -4}, DrawShape::Cube, draw_flags::kTranslucent),
		Item({3, 3, -4}, DrawShape::Cube, draw_flags::kTranslucent),
	};
	EXPECT_EQ(Split(frame).translucent, (std::vector<uint32_t>{1, 0}));
}

TEST(DrawPasses, TranslucentDistanceIsToTheBoundsCenterNotTheOrigin) {
	RenderFrame frame;
	// The first item's origin is the farther, but its bounds sit nearer: a model whose mesh hangs in front of its pivot.
	DrawItem pivot_behind = Item({0, 0, -9}, DrawShape::Mesh, draw_flags::kTranslucent);
	pivot_behind.bounds.center = {0, 0, -2};
	frame.draws = {pivot_behind, Item({0, 0, -5}, DrawShape::Cube, draw_flags::kTranslucent)};
	EXPECT_EQ(Split(frame).translucent, (std::vector<uint32_t>{1, 0}));
}

// Translucent items at one distance, each its own (entity, part).
DrawItem Glass(const flecs::entity_t entity, const uint32_t part) {
	DrawItem item = ModelPart({0, 0, -5}, kModel, draw_flags::kTranslucent);
	item.entity = entity;
	item.part = part;
	return item;
}

TEST(DrawPasses, TranslucentItemsAtOneDistanceDrawByEntityThenPart) {
	RenderFrame frame;
	frame.draws = {Glass(20, 1), Glass(10, 1), Glass(20, 0), Glass(10, 0)};
	EXPECT_EQ(Split(frame).translucent, (std::vector<uint32_t>{3, 1, 2, 0}));
}

TEST(DrawPasses, TheTranslucentOrderDoesntFollowTheFrameOrder) {
	// A table move reorders the extraction; the same items must still draw in the same order, or they flicker.
	RenderFrame before;
	before.draws = {Glass(10, 0), Glass(30, 0), Glass(20, 0)};
	RenderFrame after;
	after.draws = {Glass(30, 0), Glass(20, 0), Glass(10, 0)};

	const auto entities = [](const RenderFrame& frame) {
		std::vector<flecs::entity_t> order;
		for (const uint32_t i : Split(frame).translucent) {
			order.push_back(frame.draws[i].entity);
		}
		return order;
	};
	EXPECT_EQ(entities(before), (std::vector<flecs::entity_t>{10, 20, 30}));
	EXPECT_EQ(entities(after), entities(before));
}

TEST(DrawPasses, ASplitReplacesTheLastOne) {
	RenderFrame frame;
	frame.draws = {Item({0, 0, -5}), Item({0, 0, 5})};
	DrawPasses passes;
	SplitDrawPasses(frame, ViewFrustum(), glm::vec3{0.0F}, passes);
	frame.draws = {Item({0, 0, -5})};
	SplitDrawPasses(frame, ViewFrustum(), glm::vec3{0.0F}, passes);
	EXPECT_EQ(passes.batched, std::vector<uint32_t>{0});
	EXPECT_EQ(passes.culled, 0);
}

} // namespace
