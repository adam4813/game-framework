// Runtime Assets from scripts: an entity makes an image or a mesh, the script holds it as an Entity, writes its data and
// points an Asset Role at it, and it goes with the entity that made it unless the script destroys it first.

#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"

using engine::assets::ImageData;
using engine::assets::MeshBounds;
using engine::assets::MeshData;
using engine::render::Albedo;
using engine::render::UseMesh;

namespace {

// Declared by every script here: a 2x1 image's pixels and a triangle.
constexpr auto kData = R"(
	array<Rgba> red_blue = {Rgba(255, 0, 0, 255), Rgba(0, 0, 255, 128)};
	array<Rgba> green_green = {Rgba(0, 255, 0, 255), Rgba(0, 255, 0, 255)};
	array<vec3> corners = {vec3(0, 0, 0), vec3(2, 0, 0), vec3(0, 3, 0)};
	array<int> triangle = {0, 1, 2};
	Entity made;
)";

// A "Maker" entity running kData and `source`, after a few Frames.
struct ScriptWorld : test_support::EngineWorld {
	flecs::entity maker;

	explicit ScriptWorld(const std::string& source) {
		maker = World().entity("Maker").set<engine::render::Material>({});
		World().entity().child_of(maker).set<engine::scripting::ScriptComponent>({.inline_source = kData + source});
		Step(3);
	}
};

TEST(RuntimeAssetScript, AScriptMakesAnImageAndUsesItAsItsAlbedo) {
	const ScriptWorld w(R"(
		void OnInit(Entity self) {
			made = self.CreateImage(2, 1, red_blue);
			self.SetAlbedo(made);
		}
	)");

	const auto& image = w.maker.target<Albedo>().get<ImageData>();
	EXPECT_EQ(image.width, 2);
	EXPECT_EQ(image.height, 1);
	EXPECT_EQ(image.rgba, (std::vector<uint8_t>{255, 0, 0, 255, 0, 0, 255, 128}));
}

TEST(RuntimeAssetScript, AColorsChannelsStayWithinAByte) {
	const ScriptWorld w(R"(
		void OnInit(Entity self) {
			array<Rgba> pixel = {Rgba(300, -5, 128, 256)};
			self.SetAlbedo(self.CreateImage(1, 1, pixel));
		}
	)");

	EXPECT_EQ(w.maker.target<Albedo>().get<ImageData>().rgba, (std::vector<uint8_t>{255, 0, 128, 255}));
}

TEST(RuntimeAssetScript, AScriptRewritesAnImagesPixels) {
	const ScriptWorld w(R"(
		void OnInit(Entity self) {
			made = self.CreateImage(2, 1, red_blue);
			self.SetAlbedo(made);
			made.UpdateImage(green_green);
		}
	)");

	const auto& image = w.maker.target<Albedo>().get<ImageData>();
	EXPECT_EQ(image.rgba, (std::vector<uint8_t>{0, 255, 0, 255, 0, 255, 0, 255}));
	EXPECT_EQ(image.version, 1U);
}

TEST(RuntimeAssetScript, AScriptMakesAMeshAndWritesItsUVsAndColors) {
	const ScriptWorld w(R"(
		void OnInit(Entity self) {
			made = self.CreateMesh(corners, triangle);
			self.SetMesh(made);
			array<vec2> uvs = {vec2(0, 0), vec2(1, 0), vec2(0, 1)};
			array<vec4> colors = {vec4(1, 0, 0, 1), vec4(0, 1, 0, 1), vec4(0, 0, 1, 0.5f)};
			made.UpdateMeshUVs(uvs);
			made.UpdateMeshColors(colors);
		}
	)");

	const flecs::entity mesh = w.maker.target<UseMesh>();
	const auto& data = mesh.get<MeshData>();
	EXPECT_EQ(data.indices, (std::vector<uint32_t>{0, 1, 2}));
	EXPECT_EQ(data.uvs, (std::vector<glm::vec2>{{0, 0}, {1, 0}, {0, 1}}));
	EXPECT_EQ(data.colors, (std::vector<glm::vec4>{{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 0.5F}}));
	EXPECT_EQ(mesh.get<MeshBounds>().max, glm::vec3(2, 3, 0));
}

TEST(RuntimeAssetScript, UpdateMeshWritesUVsAndColorsAsOneVersion) {
	const ScriptWorld w(R"(
		void OnInit(Entity self) {
			made = self.CreateMesh(corners, triangle);
			self.SetMesh(made);
			made.UpdateMesh(array<vec2>(3, vec2(0.5f, 0.5f)), array<vec4>(3, vec4(1, 0, 0, 1)));
		}
	)");

	const auto& data = w.maker.target<UseMesh>().get<MeshData>();
	EXPECT_EQ(data.uvs, std::vector<glm::vec2>(3, glm::vec2{0.5F}));
	EXPECT_EQ(data.colors, std::vector<glm::vec4>(3, glm::vec4{1, 0, 0, 1}));
	EXPECT_EQ(data.version, 1U);
}

TEST(RuntimeAssetScript, ItsAssetsGoWithTheEntityThatMadeThem) {
	const ScriptWorld w(R"(
		void OnInit(Entity self) {
			self.SetAlbedo(self.CreateImage(2, 1, red_blue));
			self.SetMesh(self.CreateMesh(corners, triangle));
		}
	)");
	const flecs::entity other = w.World().entity().add<Albedo>(w.maker.target<Albedo>());
	ASSERT_EQ(w.World().count<ImageData>(), 1);

	w.maker.destruct();

	EXPECT_EQ(w.World().count<ImageData>(), 0);
	EXPECT_EQ(w.World().count<MeshData>(), 0);
	EXPECT_FALSE(other.has<Albedo>(flecs::Wildcard));
}

TEST(RuntimeAssetScript, AScriptDestroysItsAssetEarly) {
	const ScriptWorld w(R"(
		void OnInit(Entity self) {
			made = self.CreateImage(2, 1, red_blue);
			self.SetAlbedo(made);
			made.DestroyAsset();
			made.UpdateImage(green_green); // a destroyed Asset ignores it
		}
	)");

	EXPECT_EQ(w.World().count<ImageData>(), 0);
	EXPECT_FALSE(w.maker.has<Albedo>(flecs::Wildcard));
	EXPECT_TRUE(w.maker.is_alive());
}

TEST(RuntimeAssetScript, DestroyAssetLeavesWhatNoScriptMade) {
	const ScriptWorld w("void OnInit(Entity self) { self.DestroyAsset(); }");

	EXPECT_TRUE(w.maker.is_alive());
}

TEST(RuntimeAssetScript, ANullEntityRemovesTheRole) {
	const ScriptWorld w(R"(
		void OnInit(Entity self) {
			self.SetAlbedo(self.CreateImage(2, 1, red_blue));
			self.SetAlbedo(made);
		}
	)");

	EXPECT_FALSE(w.maker.has<Albedo>(flecs::Wildcard));
}

TEST(RuntimeAssetScript, AnEntityThatIsNoAssetIsRefused) {
	const ScriptWorld w("void OnInit(Entity self) { self.SetAlbedo(self); }");

	EXPECT_FALSE(w.maker.has<Albedo>(flecs::Wildcard));
}

TEST(RuntimeAssetScript, PixelsThatDontFillTheImageMakeNone) {
	const ScriptWorld w("void OnInit(Entity self) { self.SetAlbedo(self.CreateImage(3, 3, red_blue)); }");

	EXPECT_EQ(w.World().count<ImageData>(), 0);
	EXPECT_FALSE(w.maker.has<Albedo>(flecs::Wildcard));
}

TEST(RuntimeAssetScript, AnIndexPastTheVerticesMakesNoMesh) {
	const ScriptWorld w(R"(
		void OnInit(Entity self) {
			array<int> past = {0, 1, 3};
			self.SetMesh(self.CreateMesh(corners, past));
		}
	)");

	EXPECT_EQ(w.World().count<MeshData>(), 0);
}

TEST(RuntimeAssetScript, AWriteOfTheWrongSizeIsIgnored) {
	const ScriptWorld w(R"(
		void OnInit(Entity self) {
			made = self.CreateImage(2, 1, red_blue);
			self.SetAlbedo(made);
			made.UpdateImage(array<Rgba>(1));
			made.UpdateMeshUVs(array<vec2>(3)); // an image has no UVs
		}
	)");

	EXPECT_EQ(w.maker.target<Albedo>().get<ImageData>().version, 0U);
}

// PostTick runs deferred, so the Asset it makes exists at the next merge; its pair lands in the same batch.
TEST(RuntimeAssetScript, AnImageMadeInPostTickIsUsedFromTheNextMerge) {
	const ScriptWorld w(R"(
		bool done = false;
		void PostTick(Entity self, float dt) {
			if (done) { return; }
			done = true;
			self.SetAlbedo(self.CreateImage(2, 1, red_blue));
		}
	)");

	ASSERT_TRUE(w.maker.has<Albedo>(flecs::Wildcard));
	EXPECT_EQ(w.maker.target<Albedo>().get<ImageData>().width, 2);
}

} // namespace
