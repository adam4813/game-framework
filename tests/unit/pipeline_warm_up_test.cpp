#include <gtest/gtest.h>

#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "engine/render/pipeline_warm_up.hpp"

// The pipelines a Renderer warms up, derived from a hand-built RenderFrame with no world and no GPU.
namespace {

using engine::gfx::PassKind;
using engine::gfx::SurfacePipelineKey;
using namespace engine::render;

constexpr uint32_t kSamples = 4;

DrawItem Cube(const uint32_t material, const uint32_t flags = 0, const glm::vec3 scale = glm::vec3(1.0F)) {
	return {
		.shape = DrawShape::Cube,
		.shape_size = glm::vec3(1.0F),
		.material = material,
		.transform = glm::scale(glm::mat4(1.0F), scale),
		.flags = flags,
	};
}

SurfacePipelineKey
Key(const PassKind pass,
	const bool alpha_mask = false,
	const bool unlit = false,
	const bool double_sided = false,
	const bool mirrored = false) {
	return {
		.variant = {.pass = pass, .alpha_mask = alpha_mask, .unlit = unlit},
		.raster = {.double_sided = double_sided, .mirrored = mirrored},
		.samples = kSamples,
	};
}

TEST(PipelineWarmUp, DrawsOfOneMaterialShareOnePipeline) {
	RenderFrame frame;
	frame.materials = {{}};
	frame.draws = {Cube(0), Cube(0), Cube(0)};
	EXPECT_EQ(DeriveWarmUp(frame, kSamples), std::vector{Key(PassKind::Opaque)});
}

TEST(PipelineWarmUp, EachMaterialAddsThePassKindsItsDrawsUse) {
	RenderFrame frame;
	frame.materials = {
		{.fields = {.alpha_cutoff = 0.5F}},
		{.fields = {.unlit = true, .double_sided = true}},
	};
	frame.draws = {Cube(0), Cube(1, draw_flags::kTranslucent), Cube(1)};
	EXPECT_EQ(
		DeriveWarmUp(frame, kSamples),
		(std::vector{
			Key(PassKind::Opaque, false, true, true),
			Key(PassKind::Opaque, true),
			Key(PassKind::Translucent, false, true, true),
		})
	);
}

TEST(PipelineWarmUp, ACustomShaderMaterialWarmsItsShaderWithItsOwnFlags) {
	RenderFrame frame;
	frame.materials = {{}, {.surface_shader = 42, .own_flags = 0b101U}};
	frame.draws = {Cube(0), Cube(1)};

	SurfacePipelineKey custom = Key(PassKind::Opaque);
	custom.shader = 42;
	custom.variant.own_flags = 0b101U;
	EXPECT_EQ(DeriveWarmUp(frame, kSamples), (std::vector{Key(PassKind::Opaque), custom}));
}

TEST(PipelineWarmUp, TheDrawsFlagsJoinTheMaterials) {
	RenderFrame frame;
	frame.materials = {{}};
	frame.draws = {Cube(0, draw_flags::kUnlit | draw_flags::kDoubleSided)};
	EXPECT_EQ(DeriveWarmUp(frame, kSamples), std::vector{Key(PassKind::Opaque, false, true, true)});
}

TEST(PipelineWarmUp, AMirroredTransformWindsTheOtherWay) {
	RenderFrame frame;
	frame.materials = {{}};
	frame.draws = {Cube(0, 0, {-1.0F, 1.0F, 1.0F})};
	EXPECT_EQ(DeriveWarmUp(frame, kSamples), std::vector{Key(PassKind::Opaque, false, false, false, true)});
}

TEST(PipelineWarmUp, TheSampleCountIsPartOfEveryKey) {
	RenderFrame frame;
	frame.materials = {{}};
	frame.draws = {Cube(0)};
	const auto single = DeriveWarmUp(frame, 1);
	ASSERT_EQ(single.size(), 1U);
	EXPECT_EQ(single.front().samples, 1U);
}

TEST(PipelineWarmUp, ADrawWithNoMaterialWarmsNothing) {
	RenderFrame frame;
	frame.draws = {Cube(3)};
	EXPECT_TRUE(DeriveWarmUp(frame, kSamples).empty());
}

// ── The asset list's version ────────────────────────────────────────────────────────────────────

const std::vector<FrameAsset> kAssets{
	{.id = 10, .kind = engine::assets::AssetType::Texture, .version = 1},
	{.id = 11, .kind = engine::assets::AssetType::Mesh, .version = 0},
};

TEST(AssetListVersion, TheSameAssetsInAnyOrderHaveOneVersion) {
	const std::vector<FrameAsset> reordered{kAssets[1], kAssets[0]};
	EXPECT_EQ(AssetListVersion(kAssets), AssetListVersion(reordered));
}

TEST(AssetListVersion, AnAssetComingGoingOrChangingMovesIt) {
	const uint64_t version = AssetListVersion(kAssets);

	std::vector<FrameAsset> added = kAssets;
	added.push_back({.id = 12, .kind = engine::assets::AssetType::Texture, .version = 1});
	EXPECT_NE(AssetListVersion(added), version);

	const std::vector<FrameAsset> removed{kAssets[0]};
	EXPECT_NE(AssetListVersion(removed), version);

	std::vector<FrameAsset> changed = kAssets;
	changed[0].version = 2;
	EXPECT_NE(AssetListVersion(changed), version);
}

} // namespace
