// The drawing side of texture Assets (ADR 0012): the Renderer uploads each image Asset's pixels once, keeps the GPU
// texture by Asset and version, and frees it when the Asset is gone. A draw finds its texture through the material's
// Albedo pair, which RenderWith and prefab IsA both reach.

#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "recording_renderer.hpp"

using engine::platform::TextureFilter;
using engine::platform::TextureSampler;
using engine::platform::TextureWrap;
using engine::render::Albedo;
using engine::render::Material;
using engine::render::RenderWith;
using test_support::RecordingRenderer;

namespace {

struct TextureDrawWorld : test_support::RenderedWorld {
	TextureDrawWorld() { AddCamera(); }

	[[nodiscard]] flecs::entity Image() const {
		return engine::assets::CreateImage(World(), 2, 2, std::vector<uint8_t>(16, 255));
	}

	[[nodiscard]] flecs::entity Cube() const {
		return World().entity().set<engine::spatial::Transform>({}).set<engine::render::CubePrimitive>({});
	}
};

TEST(TextureDraw, AnInlineMaterialDrawsWithItsAlbedo) {
	TextureDrawWorld w;
	const auto image = w.Image();
	w.Cube().set<Material>({}).add<Albedo>(image);

	w.Frame();

	EXPECT_EQ(RecordingRenderer::Albedos(w.renderer.batched), std::vector{image.id()});
	EXPECT_NE(w.renderer.Texture(image.id()), nullptr);
}

TEST(TextureDraw, AMaterialEntityLendsItsAlbedoThroughRenderWith) {
	TextureDrawWorld w;
	const auto image = w.Image();
	const auto material = w.World().entity().set<Material>({}).add<Albedo>(image);
	w.Cube().add<RenderWith>(material);

	w.Frame();

	EXPECT_EQ(RecordingRenderer::Albedos(w.renderer.batched), std::vector{image.id()});
}

TEST(TextureDraw, AMaterialPrefabsAlbedoIsInheritedThroughIsA) {
	TextureDrawWorld w;
	const auto image = w.Image();
	const auto prefab = w.World().prefab().set<Material>({}).add<Albedo>(image);
	const auto material = w.World().entity().is_a(prefab);
	w.Cube().add<RenderWith>(material);
	w.Cube().is_a(prefab);

	w.Frame();

	EXPECT_EQ(RecordingRenderer::Albedos(w.renderer.batched), (std::vector{image.id(), image.id()}));
}

TEST(TextureDraw, AnImageIsUploadedOnceAndFreedWhenItsAssetGoes) {
	TextureDrawWorld w;
	const auto image = w.Image();
	w.Cube().set<Material>({}).add<Albedo>(image);
	const flecs::entity_t id = image.id();

	w.Frame(2);
	EXPECT_EQ(w.renderer.textures.uploaded, std::vector{id});

	image.destruct();
	w.Frame();
	EXPECT_EQ(w.renderer.textures.unloaded, std::vector{id});
	EXPECT_EQ(RecordingRenderer::Albedos(w.renderer.batched), std::vector<flecs::entity_t>{0});
}

TEST(TextureDraw, ANewerImageVersionRewritesTheGpuTexture) {
	TextureDrawWorld w;
	const auto image = w.Image();
	w.Frame();

	engine::assets::UpdateImage(image, std::vector<uint8_t>(16, 0));
	w.Frame(2);

	EXPECT_EQ(w.renderer.textures.uploaded, std::vector{image.id()});
	EXPECT_EQ(w.renderer.textures.updated, std::vector{image.id()});
}

TEST(TextureDraw, AnImageUploadsWithItsSampler) {
	TextureDrawWorld w;
	const TextureSampler smooth{.filter = TextureFilter::Linear, .wrap = TextureWrap::Clamp};
	std::ignore = engine::assets::CreateImage(w.World(), 2, 2, std::vector<uint8_t>(16, 255), smooth);

	w.Frame();

	EXPECT_EQ(w.renderer.uploadedSamplers, std::vector{smooth});
}

TEST(TextureDraw, WritingTheSamplerUploadsTheImageAfresh) {
	TextureDrawWorld w;
	const auto image = w.Image();
	w.Frame();

	image.get_mut<engine::assets::ImageData>().sampler.wrap = TextureWrap::Clamp;
	w.Frame(2);

	EXPECT_EQ(w.renderer.textures.uploaded, (std::vector{image.id(), image.id()}));
	EXPECT_EQ(w.renderer.textures.unloaded, std::vector{image.id()});
	EXPECT_EQ(w.renderer.uploadedSamplers.back().wrap, TextureWrap::Clamp);
	EXPECT_TRUE(w.renderer.textures.updated.empty());
}

} // namespace
