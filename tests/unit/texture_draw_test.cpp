// The drawing side of texture Assets: until the Renderer exists, the render module uploads each image Asset's pixels
// once, keeps the GPU texture by Asset and version, and frees it when the Asset is gone. A draw finds its texture
// through the material's Albedo pair, which RenderWith and prefab IsA both reach.

#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

using engine::platform::BatchStats;
using engine::platform::RenderCommand;
using engine::platform::TextureFilter;
using engine::platform::TextureSampler;
using engine::platform::TextureWrap;
using engine::render::Albedo;
using engine::render::Material;
using engine::render::RenderWith;

namespace {

constexpr int kFirstHandle = 10;

// Hands out texture handles from kFirstHandle and records uploads, pixel updates, unloads and the texture of each
// batched draw.
class TexturePlatform : public engine::platform::HeadlessPlatform {
public:
	std::vector<int> uploaded;
	std::vector<engine::platform::TextureSampler> uploadedSamplers;
	std::vector<int> updated;
	std::vector<int> unloaded;
	std::vector<int> drawnTextures;

	int UploadTexture(int, int, const std::vector<uint8_t>&, const engine::platform::TextureSampler sampler) override {
		const int handle = kFirstHandle + static_cast<int>(uploaded.size());
		uploaded.push_back(handle);
		uploadedSamplers.push_back(sampler);
		return handle;
	}
	void UpdateTexture(const int handle, const std::vector<uint8_t>&) override { updated.push_back(handle); }
	void UnloadTexture(const int handle) override { unloaded.push_back(handle); }
	BatchStats SubmitBatch(const std::span<const RenderCommand> commands) override {
		for (const auto& c : commands) {
			drawnTextures.push_back(c.material.texture);
		}
		return {};
	}
};

// A world on the TexturePlatform with a camera at z = 10 looking down -Z. Frame() runs the render systems by hand in
// their registration order.
struct TextureDrawWorld {
	std::unique_ptr<engine::EngineContext> ctx;
	TexturePlatform* platform{nullptr};

	TextureDrawWorld() {
		auto recording = std::make_unique<TexturePlatform>();
		platform = recording.get();
		ctx = std::make_unique<engine::EngineContext>(std::move(recording));
		World()
			.entity("Camera")
			.set<engine::spatial::Transform>({.position = {0, 0, 10}})
			.set<engine::render::Camera>({});
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }

	[[nodiscard]] flecs::entity Image() const {
		return engine::assets::CreateImage(World(), 2, 2, std::vector<uint8_t>(16, 255));
	}

	[[nodiscard]] flecs::entity Cube() const {
		return World().entity().set<engine::spatial::Transform>({}).set<engine::render::CubePrimitive>({});
	}

	void RunSystem(const std::string_view name) const {
		flecs::entity found;
		World().query_builder<>().with(flecs::System).build().each([&](const flecs::entity e) {
			if (e.name() && std::string_view{e.name().c_str()} == name) {
				found = e;
			}
		});
		ASSERT_TRUE(found) << "no system named " << name;
		World().system(found).run();
	}

	void Frame() const {
		for (const auto* name : {"SyncTextureCache", "Render3DBegin", "RenderCubes", "Render3DFlush", "Render3DEnd"}) {
			RunSystem(name);
		}
	}
};

TEST(TextureDraw, AnInlineMaterialDrawsWithItsAlbedo) {
	const TextureDrawWorld w;
	w.Cube().set<Material>({}).add<Albedo>(w.Image());

	w.Frame();

	EXPECT_EQ(w.platform->drawnTextures, std::vector{kFirstHandle});
}

TEST(TextureDraw, AMaterialEntityLendsItsAlbedoThroughRenderWith) {
	const TextureDrawWorld w;
	const auto material = w.World().entity().set<Material>({}).add<Albedo>(w.Image());
	w.Cube().add<RenderWith>(material);

	w.Frame();

	EXPECT_EQ(w.platform->drawnTextures, std::vector{kFirstHandle});
}

TEST(TextureDraw, AMaterialPrefabsAlbedoIsInheritedThroughIsA) {
	const TextureDrawWorld w;
	const auto prefab = w.World().prefab().set<Material>({}).add<Albedo>(w.Image());
	const auto material = w.World().entity().is_a(prefab);
	w.Cube().add<RenderWith>(material);
	w.Cube().is_a(prefab);

	w.Frame();

	EXPECT_EQ(w.platform->drawnTextures, (std::vector{kFirstHandle, kFirstHandle}));
}

TEST(TextureDraw, AnImageIsUploadedOnceAndFreedWhenItsAssetGoes) {
	const TextureDrawWorld w;
	const auto image = w.Image();
	w.Cube().set<Material>({}).add<Albedo>(image);

	w.Frame();
	w.Frame();
	EXPECT_EQ(w.platform->uploaded, std::vector{kFirstHandle});

	image.destruct();
	w.Frame();
	EXPECT_EQ(w.platform->unloaded, std::vector{kFirstHandle});
	EXPECT_EQ(w.platform->drawnTextures.back(), -1);
}

TEST(TextureDraw, ANewerImageVersionRewritesTheGpuTexture) {
	const TextureDrawWorld w;
	const auto image = w.Image();
	w.Frame();

	engine::assets::UpdateImage(image, std::vector<uint8_t>(16, 0));
	w.Frame();
	w.Frame();

	EXPECT_EQ(w.platform->uploaded, std::vector{kFirstHandle});
	EXPECT_EQ(w.platform->updated, std::vector{kFirstHandle});
}

TEST(TextureDraw, AnImageUploadsWithItsSampler) {
	const TextureDrawWorld w;
	const TextureSampler smooth{.filter = TextureFilter::Linear, .wrap = TextureWrap::Clamp};
	std::ignore = engine::assets::CreateImage(w.World(), 2, 2, std::vector<uint8_t>(16, 255), smooth);

	w.Frame();

	EXPECT_EQ(w.platform->uploadedSamplers, std::vector{smooth});
}

TEST(TextureDraw, WritingTheSamplerUploadsTheImageAfresh) {
	const TextureDrawWorld w;
	const auto image = w.Image();
	w.Frame();

	image.get_mut<engine::assets::ImageData>().sampler.wrap = TextureWrap::Clamp;
	w.Frame();
	w.Frame();

	EXPECT_EQ(w.platform->uploaded, (std::vector{kFirstHandle, kFirstHandle + 1}));
	EXPECT_EQ(w.platform->unloaded, std::vector{kFirstHandle});
	EXPECT_EQ(w.platform->uploadedSamplers.back().wrap, TextureWrap::Clamp);
	EXPECT_TRUE(w.platform->updated.empty());
}

} // namespace
