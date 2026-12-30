// Texture Assets (ADR 0012): a texture file becomes one Asset entity holding its decoded pixels, shared by every
// entity that points at it through an Asset Role pair, and destroyed when the last pair goes.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"

using engine::assets::Albedo;
using engine::assets::AssetPath;
using engine::assets::ImageData;
using engine::assets::LoadTexture;
using engine::assets::NormalMap;

namespace {

void AppendLittleEndian(std::string& out, const uint16_t value) {
	out.push_back(static_cast<char>(value & 0xFFU));
	out.push_back(static_cast<char>(value >> 8U));
}

// Writes a `width` x `height` uncompressed TGA image of one opaque color, so the test commits no binary asset.
// Each test's files carry its name, since tests may run as parallel processes that share the folder.
std::filesystem::path WriteTga(const std::string& name, const uint16_t width, const uint16_t height) {
	static std::atomic<int> counter{0};
	const auto dir = std::filesystem::temp_directory_path() / "texture_asset_test";
	std::filesystem::create_directories(dir);
	const std::string test = testing::UnitTest::GetInstance()->current_test_info()->name();
	const auto path = dir / (test + "_" + std::to_string(counter++) + "_" + name);

	std::string tga(12, '\0');
	tga[2] = 2; // uncompressed true color
	AppendLittleEndian(tga, width);
	AppendLittleEndian(tga, height);
	tga.push_back(32);   // bits per pixel
	tga.push_back(0x28); // 8 bits of alpha, first row at the top
	for (uint32_t i = 0; i < uint32_t{width} * height; ++i) {
		tga.append(
			{static_cast<char>(50), static_cast<char>(100), static_cast<char>(200), static_cast<char>(255)}
		); // BGRA
	}

	std::ofstream file(path, std::ios::binary);
	file.write(tga.data(), static_cast<std::streamsize>(tga.size()));
	return path;
}

struct TextureWorld : test_support::EngineWorld {
	std::string path = WriteTga("brick.tga", 3, 2).string();
};

TEST(TextureAsset, TwoUsersOfOnePathShareOneAsset) {
	const TextureWorld w;
	const auto a = w.World().entity().add<Albedo>(LoadTexture(w.World(), w.path));
	const auto b = w.World().entity().add<Albedo>(LoadTexture(w.World(), w.path));

	EXPECT_EQ(a.target<Albedo>(), b.target<Albedo>());
	EXPECT_EQ(a.target<Albedo>().get<AssetPath>().path, w.path);
}

TEST(TextureAsset, AHeadlessWorldKnowsTheRealSizeOfALoadedTexture) {
	const TextureWorld w;
	const auto& image = LoadTexture(w.World(), w.path).get<ImageData>();

	EXPECT_EQ(image.width, 3);
	EXPECT_EQ(image.height, 2);
	EXPECT_EQ(image.rgba.size(), 3U * 2U * 4U);
	EXPECT_EQ(image.rgba[0], 200);
}

TEST(TextureAsset, TheAssetIsDestroyedWhenTheLastPairGoes) {
	TextureWorld w;
	const auto a = w.World().entity().add<Albedo>(LoadTexture(w.World(), w.path));
	const auto b = w.World().entity().add<NormalMap>(LoadTexture(w.World(), w.path));
	const flecs::entity texture = a.target<Albedo>();

	a.remove<Albedo>(texture);
	w.Step();
	EXPECT_TRUE(texture.is_alive());

	b.destruct();
	w.Step();
	EXPECT_FALSE(texture.is_alive());
	EXPECT_NE(LoadTexture(w.World(), w.path), texture); // the path loads a new asset
}

// A path released and loaded again before the next Frame (a scene reload) is the same Asset: the file isn't read twice.
TEST(TextureAsset, ATextureLoadedAgainBeforeTheNextFrameIsKept) {
	TextureWorld w;
	const auto a = w.World().entity().add<Albedo>(LoadTexture(w.World(), w.path));
	const flecs::entity texture = a.target<Albedo>();

	a.destruct();
	const auto b = w.World().entity().add<Albedo>(LoadTexture(w.World(), w.path));
	EXPECT_EQ(b.target<Albedo>(), texture);

	w.Step();
	EXPECT_TRUE(texture.is_alive());

	b.destruct();
	w.Step();
	EXPECT_FALSE(texture.is_alive()); // still goes with its last user
}

// The Frame points at each Asset's pixels until its next extraction, and the Renderer reads them after the Step (a
// scene switch releases the old scene's textures): no Frame may hold an Asset its own Step destroyed.
TEST(TextureAsset, TheFrameNeverHoldsATextureItsStepDestroyed) {
	TextureWorld w;
	const auto a = w.World().entity().add<Albedo>(LoadTexture(w.World(), w.path));
	const flecs::entity texture = a.target<Albedo>();
	w.Step();

	a.destruct();
	w.Step();

	EXPECT_FALSE(texture.is_alive());
	for (const engine::render::FrameAsset& asset : w.World().get<engine::render::RenderFrame>().assets) {
		EXPECT_TRUE(w.World().is_alive(asset.id)) << "the Frame holds destroyed Asset " << asset.id;
	}
}

TEST(TextureAsset, ARoleHoldsOneTextureAndSwappingItReleasesTheOld) {
	TextureWorld w;
	const std::string other = WriteTga("stone.tga", 1, 1).string();
	const auto e = w.World().entity().add<Albedo>(LoadTexture(w.World(), w.path));
	const flecs::entity first = e.target<Albedo>();

	e.add<Albedo>(LoadTexture(w.World(), other));
	w.Step();

	EXPECT_EQ(e.target<Albedo>().get<AssetPath>().path, other);
	EXPECT_FALSE(first.is_alive());
}

// One entity lets go of a texture as another takes it up in the same deferred batch (a scene swapping one user of a
// path for another inside a system): the texture must survive for the new user.
TEST(TextureAsset, ATextureReleasedAndTakenUpInOneDeferredBatchSurvives) {
	TextureWorld w;
	const auto old_user = w.World().entity();
	engine::assets::UsePath<Albedo>(old_user, w.path);
	const auto new_user = w.World().entity();

	const flecs::world stage = w.World().get_stage(0);
	stage.entity(old_user).destruct();
	engine::assets::UsePath<Albedo>(stage.entity(new_user), w.path);
	stage.merge();
	w.Step();

	ASSERT_TRUE(new_user.has<Albedo>(flecs::Wildcard));
	EXPECT_EQ(new_user.target<Albedo>().get<AssetPath>().path, w.path);
}

TEST(TextureAsset, DeletingTheTextureRemovesThePair) {
	const TextureWorld w;
	const auto a = w.World().entity().add<Albedo>(LoadTexture(w.World(), w.path));
	const auto b = w.World().entity().add<Albedo>(LoadTexture(w.World(), w.path));

	a.target<Albedo>().destruct();

	EXPECT_FALSE(a.has<Albedo>(flecs::Wildcard));
	EXPECT_FALSE(b.has<Albedo>(flecs::Wildcard));
}

TEST(TextureAsset, AMissingFileIsStillOneAssetForItsPathWithNoPixels) {
	const TextureWorld w;
	const auto e = w.World().entity().add<Albedo>(LoadTexture(w.World(), "missing/nothing.png"));

	const flecs::entity texture = e.target<Albedo>();
	EXPECT_EQ(texture.get<AssetPath>().path, "./missing/nothing.png");
	EXPECT_EQ(texture.get<ImageData>().width, 0);
	EXPECT_EQ(LoadTexture(w.World(), "missing/nothing.png"), texture);
}

TEST(TextureAsset, AnEmptyPathIsNoAsset) {
	const TextureWorld w;
	EXPECT_FALSE(LoadTexture(w.World(), ""));
}

TEST(TextureAsset, APrefabsTextureIsInheritedByItsInstances) {
	const TextureWorld w;
	const auto prefab = w.World().prefab().add<Albedo>(LoadTexture(w.World(), w.path));
	const auto instance = w.World().entity().is_a(prefab);

	EXPECT_EQ(instance.target<Albedo>(), prefab.target<Albedo>());
}

TEST(TextureAsset, ARelativePathAndItsResolvedPathShareOneTexture) {
	const TextureWorld w;
	const flecs::entity texture = LoadTexture(w.World(), "missing/nothing.png");
	const std::string resolved = texture.get<AssetPath>().path;

	EXPECT_EQ(resolved, "./missing/nothing.png");
	EXPECT_EQ(LoadTexture(w.World(), resolved), texture);
	EXPECT_EQ(
		engine::assets::FindPathAsset(w.World(), engine::assets::AssetType::Texture, "missing/nothing.png"),
		texture
	);
}

TEST(TextureAsset, UsePathAddsThePairAndAnEmptyPathRemovesIt) {
	TextureWorld w;
	const auto e = w.World().entity();

	engine::assets::UsePath<Albedo>(e, w.path);
	const flecs::entity texture = e.target<Albedo>();
	EXPECT_EQ(texture.get<AssetPath>().path, w.path);

	engine::assets::UsePath<Albedo>(e, "");
	EXPECT_FALSE(e.has<Albedo>(flecs::Wildcard));
	w.Step();
	EXPECT_FALSE(texture.is_alive());
}

TEST(TextureAsset, ARuntimeImageHasNoPathAndSurvivesUntilItsMakerDestroysIt) {
	const TextureWorld w;
	const flecs::entity image = engine::assets::CreateImage(w.World(), 2, 2, std::vector<uint8_t>(16, 255));
	const auto e = w.World().entity().add<Albedo>(image);

	e.destruct();

	EXPECT_TRUE(image.is_alive());
	EXPECT_FALSE(image.has<AssetPath>());
	EXPECT_EQ(image.get<ImageData>().width, 2);
}

// Where a test script writes the albedo path it read.
struct AlbedoProbe {
	std::string path{"unset"};
};

// A "Cube" entity drawing with a "Material" entity through RenderWith, the material's albedo at `albedo` (none when
// empty), and a script running `source` on the cube, after a few Frames.
struct ScriptWorld : test_support::EngineWorld {
	flecs::entity material;
	flecs::entity cube;

	ScriptWorld(const std::string& albedo, const std::string& source) {
		flecs::world& world = World();
		world.component<AlbedoProbe>().member(&AlbedoProbe::path, "path");
		engine::scripting::RegisterComponentForScripts(world, world.component<AlbedoProbe>());
		material = world.entity("Material").set<engine::assets::Material>({});
		engine::assets::UsePath<Albedo>(material, albedo);
		cube = world.entity("Cube").set<AlbedoProbe>({}).add<engine::render::RenderWith>(material);
		world.entity().child_of(cube).set<engine::scripting::ScriptComponent>({.inline_source = source});
		Step(3);
	}
};

TEST(TextureScript, GetAlbedoReadsThePathOfTheMaterialsTexture) {
	const std::string path = WriteTga("brick.tga", 1, 1).generic_string();
	const ScriptWorld w(path, R"(
		void Tick(Entity self, float dt) { self.GetAlbedoProbe().path = self.GetAlbedo(); }
	)");

	EXPECT_EQ(w.cube.get<AlbedoProbe>().path, path);
}

TEST(TextureScript, SetAlbedoPointsTheMaterialNotTheCubeAtThePath) {
	const std::string path = WriteTga("brick.tga", 1, 1).generic_string();
	const ScriptWorld w("", "void Tick(Entity self, float dt) { self.SetAlbedo('" + path + "'); }");

	EXPECT_EQ(w.material.target<Albedo>().get<AssetPath>().path, path);
	EXPECT_FALSE(w.cube.has<Albedo>(flecs::Wildcard));
}

TEST(TextureScript, SetAlbedoWithAnEmptyPathRemovesTheMaterialsTexture) {
	const std::string path = WriteTga("brick.tga", 1, 1).generic_string();
	const ScriptWorld w(path, R"(void Tick(Entity self, float dt) { self.SetAlbedo(""); })");

	EXPECT_FALSE(w.material.has<Albedo>(flecs::Wildcard));
	EXPECT_EQ(w.World().count<ImageData>(), 0);
}

// The renderer draws an entity that has its own Material with that Material, so its roles are the ones scripts reach.
TEST(TextureScript, SetAlbedoPointsTheEntityItselfWhenItHasItsOwnMaterial) {
	const std::string path = WriteTga("brick.tga", 1, 1).generic_string();
	ScriptWorld w("", "void Tick(Entity self, float dt) { self.SetAlbedo('" + path + "'); }");
	w.cube.set<engine::assets::Material>({});
	w.material.remove<Albedo>(flecs::Wildcard);

	w.Step();

	EXPECT_EQ(w.cube.target<Albedo>().get<AssetPath>().path, path);
	EXPECT_FALSE(w.material.has<Albedo>(flecs::Wildcard));
}

// What Get returns is under the AssetRoot already, so setting it back names the same Asset (#382).
TEST(TextureScript, APathReadFromARoleCanBeSetBack) {
	const ScriptWorld w("", R"(
		void Tick(Entity self, float dt) {
			self.SetAlbedo("textures/x.png");
			self.SetNormalMap(self.GetAlbedo());
		}
	)");

	const flecs::entity texture = w.material.target<Albedo>();
	EXPECT_EQ(texture.get<AssetPath>().path, "./textures/x.png");
	EXPECT_EQ(w.material.target<NormalMap>(), texture);
}

TEST(TextureScript, TheOtherMaterialRolesReachTheMaterialToo) {
	const ScriptWorld w("", R"(
		void Tick(Entity self, float dt) {
			self.SetNormalMap("normal.png");
			self.SetOrmMap("orm.png");
			self.SetEmissiveMap("glow.png");
			self.SetSurfaceShader("water.wgsl");
			self.GetAlbedoProbe().path = self.GetNormalMap() + " " + self.GetOrmMap() + " " + self.GetEmissiveMap() + " "
				+ self.GetSurfaceShader();
		}
	)");

	EXPECT_EQ(w.cube.get<AlbedoProbe>().path, "./normal.png ./orm.png ./glow.png ./water.wgsl");
	EXPECT_EQ(w.material.target<NormalMap>().get<AssetPath>().path, "./normal.png");
	EXPECT_EQ(w.material.target<engine::assets::UseShader>().get<AssetPath>().path, "./water.wgsl");
	EXPECT_FALSE(w.cube.has<NormalMap>(flecs::Wildcard));
}

} // namespace
