// The glTF importer (ADR 0012): one read of a model file into the CPU data its mesh and animation-set Assets hold. Each
// test writes the small .glb it needs at run time, so no binary asset is committed, except Sandbox's robot.

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "engine/assets/gltf_importer.hpp"
#include "gltf_writer.hpp"

using engine::assets::AlphaMode;
using engine::assets::ChannelPath;
using engine::assets::ImportGltfClips;
using engine::assets::ImportGltfModel;
using engine::assets::Interpolation;
using test_support::GlbBuilder;

namespace {

// A unit quad in the XY plane, (0, 0, 0) to (1, 1, 0), wound counter-clockwise seen from +z.
const std::vector<float> kQuad = {0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0};
const std::vector<uint16_t> kQuadIndices = {0, 1, 2, 0, 2, 3};

// A file whose one node draws the quad, with `extra` JSON members (extensions) and `primitive` members added.
std::string QuadFile(const std::string& name, const std::string& extra, const std::string& primitive = "") {
	GlbBuilder glb;
	const int positions = glb.Floats(kQuad, "VEC3");
	const int indices = glb.U16(kQuadIndices, "SCALAR");
	return glb
		.Write(
			name,
			R"("nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":)"
				+ std::to_string(positions)
				+ R"(},"indices":)"
				+ std::to_string(indices)
				+ primitive
				+ "}]}]"
				+ extra
		)
		.string();
}

TEST(GltfImporter, PartsFollowTheNodesInFileOrderThenEachNodesPrimitives) {
	const auto path = test_support::WritePartsGlb("parts.glb", 3);
	const auto model = ImportGltfModel(path.string());
	ASSERT_TRUE(model.has_value()) << model.error();

	// Primitive k is the quad moved up 2k; each part is its own six indices into the shared streams.
	const auto& parts = model->parts.parts;
	ASSERT_EQ(parts.size(), 3U);
	for (uint32_t k = 0; k < 3; ++k) {
		EXPECT_EQ(parts[k].first_index, 6 * k);
		EXPECT_EQ(parts[k].index_count, 6U);
		EXPECT_FLOAT_EQ(parts[k].bounds.min.y, 2.0F * static_cast<float>(k));
		EXPECT_FLOAT_EQ(parts[k].bounds.max.y, 2.0F * static_cast<float>(k) + 1.0F);
	}
	EXPECT_EQ(model->mesh.positions.size(), 12U);
	EXPECT_EQ(model->mesh.indices[6], 4U); // part 1's first index points past part 0's four vertices
}

TEST(GltfImporter, NodesListedLaterInTheFileComeLaterWhateverTheSceneOrder) {
	GlbBuilder glb;
	const int positions = glb.Floats(kQuad, "VEC3");
	const auto path = glb.Write(
		"order.glb",
		R"("scene":0,"scenes":[{"nodes":[1,0]}],)"
		R"("nodes":[{"mesh":0,"translation":[0,10,0]},{"mesh":0,"translation":[0,20,0]}],)"
		R"("meshes":[{"primitives":[{"attributes":{"POSITION":)"
			+ std::to_string(positions)
			+ "}}]}]"
	);
	const auto model = ImportGltfModel(path.string());
	ASSERT_TRUE(model.has_value()) << model.error();

	ASSERT_EQ(model->parts.parts.size(), 2U);
	EXPECT_FLOAT_EQ(model->parts.parts[0].bounds.min.y, 10.0F);
	EXPECT_FLOAT_EQ(model->parts.parts[1].bounds.min.y, 20.0F);
}

TEST(GltfImporter, AStaticNodesWholeTransformIsBakedIntoItsVertices) {
	GlbBuilder glb;
	const int positions = glb.Floats(kQuad, "VEC3");
	// The child sits 10 along x inside a parent turned a quarter about z (x becomes y) and moved 5 up z.
	const auto path = glb.Write(
		"baked.glb",
		R"("nodes":[{"children":[1],"translation":[0,0,5],"rotation":[0,0,0.70710678,0.70710678]},)"
		R"({"mesh":0,"translation":[10,0,0]}],)"
		R"("meshes":[{"primitives":[{"attributes":{"POSITION":)"
			+ std::to_string(positions)
			+ "}}]}]"
	);
	const auto model = ImportGltfModel(path.string());
	ASSERT_TRUE(model.has_value()) << model.error();

	const auto& bounds = model->parts.parts.at(0).bounds;
	EXPECT_NEAR(bounds.min.x, -1.0F, 1e-5F);
	EXPECT_NEAR(bounds.max.x, 0.0F, 1e-5F);
	EXPECT_NEAR(bounds.min.y, 10.0F, 1e-5F);
	EXPECT_NEAR(bounds.max.y, 11.0F, 1e-5F);
	EXPECT_NEAR(bounds.min.z, 5.0F, 1e-5F);
	// The normal, derived from the triangles since the file gives none, turns with the node: still +z.
	EXPECT_NEAR(model->mesh.normals.at(0).z, 1.0F, 1e-5F);
}

// Two joints: Root at the origin and Tip 2 up, its child. The quad's bottom vertices follow Root, its top ones Tip.
struct SkinnedQuad {
	std::filesystem::path path;

	explicit SkinnedQuad(const std::string& node_transform = "") :
			path(test_support::WriteSkinnedQuadGlb("skinned.glb", node_transform)) {}
};

TEST(GltfImporter, ASkinHoldsItsJointsNamesParentsRestPoseAndInverseBinds) {
	const SkinnedQuad file;
	const auto model = ImportGltfModel(file.path.string());
	ASSERT_TRUE(model.has_value()) << model.error();
	ASSERT_TRUE(model->mesh.skin.has_value());

	const auto& skin = *model->mesh.skin;
	EXPECT_EQ(skin.joint_names, (std::vector<std::string>{"Root", "Tip"}));
	EXPECT_EQ(skin.parents, (std::vector<int>{-1, 0}));
	EXPECT_FLOAT_EQ(skin.rest_pose.at(1).translation.y, 2.0F);
	EXPECT_FLOAT_EQ(skin.inverse_binds.at(1)[3].y, -2.0F);
	EXPECT_EQ(model->mesh.joints.at(2).x, 1U);
	EXPECT_FLOAT_EQ(model->mesh.weights.at(2).x, 1.0F);
}

TEST(GltfImporter, AJointsRadiusIsItsFarthestWeightedVertexInBindSpace) {
	const SkinnedQuad file;
	const auto model = ImportGltfModel(file.path.string());
	ASSERT_TRUE(model.has_value()) << model.error();

	// Root: (1, 0, 0) is 1 away. Tip, at (0, 2, 0) in the bind pose: (1, 1, 0) is sqrt(2) away.
	const auto& radii = model->mesh.skin->joint_radii;
	EXPECT_FLOAT_EQ(radii.at(0), 1.0F);
	EXPECT_FLOAT_EQ(radii.at(1), std::sqrt(2.0F));
}

TEST(GltfImporter, ASkinnedNodesOwnTransformIsIgnoredAsGltfSays) {
	const SkinnedQuad file(R"(,"translation":[100,0,0])");
	const auto model = ImportGltfModel(file.path.string());
	ASSERT_TRUE(model.has_value()) << model.error();

	EXPECT_FLOAT_EQ(model->parts.parts.at(0).bounds.min.x, 0.0F);
}

// An animated file with no skin: Base (a static quad moved 5 along x), and Body (static, 2 up, no mesh) holding Arm (1
// up, its translation animated), which holds Hand (a static quad 1 along z).
std::filesystem::path RigidFile() {
	GlbBuilder glb;
	const int positions = glb.Floats(kQuad, "VEC3");
	const int times = glb.Floats({0.0F, 1.0F}, "SCALAR");
	const int lifts = glb.Floats({0, 1, 0, 0, 2, 0}, "VEC3");
	return glb.Write(
		"rigid.glb",
		R"("nodes":[)"
		R"({"name":"Base","mesh":0,"translation":[5,0,0]},)"
		R"({"name":"Body","translation":[0,2,0],"children":[2]},)"
		R"({"name":"Arm","translation":[0,1,0],"children":[3]},)"
		R"({"name":"Hand","mesh":0,"translation":[0,0,1]}],)"
		R"("meshes":[{"primitives":[{"attributes":{"POSITION":)"
			+ std::to_string(positions)
			+ R"(}}]}],"animations":[{"name":"Lift","channels":[{"sampler":0,"target":{"node":2,"path":"translation"}}],)"
			+ R"("samplers":[{"input":)"
			+ std::to_string(times)
			+ R"(,"output":)"
			+ std::to_string(lifts)
			+ "}]}]"
	);
}

TEST(GltfImporter, AnAnimatedFileWithNoSkinGetsARigidOneJointPerAnimatedNodeAndItsAncestorsUnderAnIdentityRoot) {
	const auto model = ImportGltfModel(RigidFile().string());
	ASSERT_TRUE(model.has_value()) << model.error();
	ASSERT_TRUE(model->mesh.skin.has_value());

	const auto& skin = *model->mesh.skin;
	// The root (unnamed, so no clip drives it), then Body (Arm's ancestor) and Arm, in file order.
	EXPECT_EQ(skin.joint_names, (std::vector<std::string>{"", "Body", "Arm"}));
	EXPECT_EQ(skin.parents, (std::vector<int>{-1, 0, 1}));
	EXPECT_EQ(skin.inverse_binds.at(0), glm::mat4(1.0F));
	EXPECT_FLOAT_EQ(skin.rest_pose.at(2).translation.y, 1.0F); // Arm's own, relative to Body
	EXPECT_FLOAT_EQ(skin.inverse_binds.at(2)[3].y, -3.0F);     // Arm is 3 up in the bind pose
}

TEST(GltfImporter, ARigidSkinsVerticesWeighOneOnTheirNodesNearestJoint) {
	const auto model = ImportGltfModel(RigidFile().string());
	ASSERT_TRUE(model.has_value()) << model.error();
	const auto& mesh = model->mesh;
	ASSERT_EQ(mesh.positions.size(), 8U); // Base's quad, then Hand's

	for (size_t v = 0; v < 8; ++v) {
		SCOPED_TRACE(v);
		EXPECT_EQ(mesh.joints.at(v), glm::u16vec4(v < 4 ? 0 : 2, 0, 0, 0)); // Base: the root; Hand: Arm
		EXPECT_EQ(mesh.weights.at(v), glm::vec4(1, 0, 0, 0));
	}
	// Vertices stay baked where the bind pose puts them: Hand's quad starts at (0, 3, 1).
	EXPECT_EQ(mesh.positions.at(4), glm::vec3(0, 3, 1));
	// Radii in each joint's bind space: the root's farthest is Base's (6, 1, 0); Arm's is Hand's (1, 1, 1); Body has none.
	EXPECT_FLOAT_EQ(mesh.skin->joint_radii.at(0), std::sqrt(37.0F));
	EXPECT_FLOAT_EQ(mesh.skin->joint_radii.at(1), 0.0F);
	EXPECT_FLOAT_EQ(mesh.skin->joint_radii.at(2), std::sqrt(3.0F));
}

TEST(GltfImporter, AFileWithNeitherSkinNorAnimationHasNoSkin) {
	const auto model = ImportGltfModel(test_support::WritePartsGlb("still.glb", 1).string());
	ASSERT_TRUE(model.has_value()) << model.error();

	EXPECT_FALSE(model->mesh.skin.has_value());
}

TEST(GltfImporter, AMirroringNodeKeepsItsFacesPointingOut) {
	GlbBuilder glb;
	const int positions = glb.Floats(kQuad, "VEC3");
	std::vector<float> right;
	for (size_t i = 0; i < kQuad.size() / 3; ++i) right.insert(right.end(), {1, 0, 0, 1});
	const int tangents = glb.Floats(right, "VEC4");
	const auto path = glb.Write(
		"mirrored.glb",
		R"("nodes":[{"mesh":0,"scale":[-1,1,1]}],"meshes":[{"primitives":[{"attributes":{"POSITION":)"
			+ std::to_string(positions)
			+ R"(,"TANGENT":)"
			+ std::to_string(tangents)
			+ "}}]}]"
	);
	const auto model = ImportGltfModel(path.string());
	ASSERT_TRUE(model.has_value()) << model.error();

	// Mirrored in x, the quad's first triangle would face -z: two corners swap so it still faces +z.
	EXPECT_EQ(model->mesh.indices, (std::vector<uint32_t>{0, 2, 1}));
	EXPECT_NEAR(model->mesh.normals.at(0).z, 1.0F, 1e-5F);
	// The bitangent, cross(normal, tangent) * w, still points up: the mirror leaves y alone.
	EXPECT_EQ(model->mesh.tangents.at(0), glm::vec4(-1.0F, 0.0F, 0.0F, -1.0F));
}

// Strips and fans come after every triangle list, in the same order among themselves.
TEST(GltfImporter, StripsAndFansBecomeTrianglesAfterTheTriangleListsAndUnindexedPrimitivesGetIndices) {
	GlbBuilder glb;
	const int positions = glb.Floats(kQuad, "VEC3");
	const std::string attributes = R"({"attributes":{"POSITION":)" + std::to_string(positions) + "}";
	const auto path = glb.Write(
		"modes.glb",
		R"("nodes":[{"mesh":0}],"meshes":[{"primitives":[)"
			+ attributes
			+ R"(,"mode":5},)"
			+ attributes
			+ R"(,"mode":6},)"
			+ attributes
			+ "}]}]"
	);
	const auto model = ImportGltfModel(path.string());
	ASSERT_TRUE(model.has_value()) << model.error();

	const auto& parts = model->parts.parts;
	ASSERT_EQ(parts.size(), 3U);
	const auto indices_of = [&](const size_t part) {
		const auto first = model->mesh.indices.begin() + parts[part].first_index;
		std::vector<uint32_t> out(first, first + parts[part].index_count);
		for (uint32_t& i : out) i -= static_cast<uint32_t>(4 * part); // relative to the part's own vertices
		return out;
	};
	EXPECT_EQ(indices_of(0), (std::vector<uint32_t>{0, 1, 2})); // the list, no indices: whole triangles in order
	EXPECT_EQ(indices_of(1), (std::vector<uint32_t>{0, 1, 2, 2, 1, 3})); // strip: every other triangle flipped
	EXPECT_EQ(indices_of(2), (std::vector<uint32_t>{0, 1, 2, 0, 2, 3})); // fan around vertex 0
}

TEST(GltfImporter, AStreamOnlySomePrimitivesHaveIsFilledForTheRest) {
	GlbBuilder glb;
	const int positions = glb.Floats(kQuad, "VEC3");
	const int uvs = glb.Floats({0, 0, 1, 0, 1, 1, 0, 1}, "VEC2");
	const auto path = glb.Write(
		"streams.glb",
		R"("nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":)"
			+ std::to_string(positions)
			+ R"(}},{"attributes":{"POSITION":)"
			+ std::to_string(positions)
			+ R"(,"TEXCOORD_0":)"
			+ std::to_string(uvs)
			+ "}}]}]"
	);
	const auto model = ImportGltfModel(path.string());
	ASSERT_TRUE(model.has_value()) << model.error();

	const auto& mesh = model->mesh;
	ASSERT_EQ(mesh.uv0.size(), 8U);
	EXPECT_EQ(mesh.uv0[2], glm::vec2(0.0F)); // the first primitive has none
	EXPECT_EQ(mesh.uv0[6], glm::vec2(1.0F));
	EXPECT_TRUE(mesh.colors.empty()); // no primitive has COLOR_0
	EXPECT_TRUE(mesh.tangents.empty());
}

TEST(GltfImporter, AFileUsingDracoMeshoptOrKtx2FailsNamingTheExtension) {
	for (const std::string extension :
		 {"KHR_draco_mesh_compression", "EXT_meshopt_compression", "KHR_meshopt_compression", "KHR_texture_basisu"}) {
		const auto path = QuadFile("compressed.glb", R"(,"extensionsUsed":[")" + extension + R"("])");
		const auto model = ImportGltfModel(path);
		ASSERT_FALSE(model.has_value()) << extension;
		EXPECT_NE(model.error().find(extension), std::string::npos) << model.error();
		EXPECT_FALSE(ImportGltfClips(path).has_value());
	}
}

TEST(GltfImporter, AFileRequiringAnUnknownExtensionFailsNamingIt) {
	const auto path =
		QuadFile("unknown.glb", R"(,"extensionsUsed":["EXT_made_up"],"extensionsRequired":["EXT_made_up"])");
	const auto model = ImportGltfModel(path);

	ASSERT_FALSE(model.has_value());
	EXPECT_NE(model.error().find("requires EXT_made_up"), std::string::npos) << model.error();
}

TEST(GltfImporter, AFileRequiringMeshQuantizationLoads) {
	const auto path = QuadFile(
		"quantized.glb",
		R"(,"extensionsUsed":["KHR_mesh_quantization"],"extensionsRequired":["KHR_mesh_quantization"])"
	);
	EXPECT_TRUE(ImportGltfModel(path).has_value());
}

TEST(GltfImporter, AMissingFileFailsSayingSo) {
	const auto model = ImportGltfModel("does/not/exist.glb");
	ASSERT_FALSE(model.has_value());
	EXPECT_NE(model.error().find("does/not/exist.glb"), std::string::npos);
}

TEST(GltfImporter, MorphTargetsSecondUvsAndTextureTransformsWarnAndAreIgnored) {
	GlbBuilder glb;
	const int positions = glb.Floats(kQuad, "VEC3");
	const int uvs = glb.Floats({0, 0, 1, 0, 1, 1, 0, 1}, "VEC2");
	const auto path = glb.Write(
		"ignored.glb",
		R"("extensionsUsed":["KHR_texture_transform"],"nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":)"
		R"({"POSITION":)"
			+ std::to_string(positions)
			+ R"(,"TEXCOORD_1":)"
			+ std::to_string(uvs)
			+ R"(},"targets":[{"POSITION":)"
			+ std::to_string(positions)
			+ "}]}]}]"
	);
	const auto model = ImportGltfModel(path.string());
	ASSERT_TRUE(model.has_value()) << model.error();

	const auto warned = [&](const std::string& text) {
		return std::ranges::any_of(model->warnings, [&](const std::string& w) {
			return w.find(text) != std::string::npos;
		});
	};
	EXPECT_TRUE(warned("morph targets"));
	EXPECT_TRUE(warned("TEXCOORD_1"));
	EXPECT_TRUE(warned("KHR_texture_transform"));
	EXPECT_EQ(model->parts.parts.size(), 1U); // still imported
}

TEST(GltfImporter, MaterialsKeepTheirFactorsModesAndImages) {
	GlbBuilder glb;
	const int positions = glb.Floats(kQuad, "VEC3");
	const int image_view = glb.View("not really a png");
	const auto path = glb.Write(
		"materials.glb",
		R"("nodes":[{"mesh":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":)"
			+ std::to_string(positions)
			+ R"(},"material":1}]}],)"
			  R"("images":[{"uri":"textures/bark%20map.png"},{"bufferView":)"
			+ std::to_string(image_view)
			+ R"(,"mimeType":"image/png"}],)"
			  R"("textures":[{"source":0},{"source":1}],)"
			  R"("materials":[{"name":"Bark","pbrMetallicRoughness":{"baseColorFactor":[1,0.5,0.25,1],)"
			  R"("baseColorTexture":{"index":0},"metallicRoughnessTexture":{"index":1}},)"
			  R"("normalTexture":{"index":1},"alphaMode":"MASK","alphaCutoff":0.3,"doubleSided":true},)"
			  R"({"alphaMode":"BLEND"}])"
	);
	const auto model = ImportGltfModel(path.string());
	ASSERT_TRUE(model.has_value()) << model.error();

	ASSERT_EQ(model->materials.size(), 2U);
	const auto& bark = model->materials[0];
	EXPECT_EQ(bark.name, "Bark");
	EXPECT_EQ(bark.base_color, glm::vec4(1.0F, 0.5F, 0.25F, 1.0F));
	EXPECT_EQ(bark.alpha_mode, AlphaMode::Mask);
	EXPECT_FLOAT_EQ(bark.alpha_cutoff, 0.3F);
	EXPECT_TRUE(bark.double_sided);
	EXPECT_EQ(bark.base_color_image, 0);
	EXPECT_EQ(bark.metallic_roughness_image, 1);
	EXPECT_EQ(bark.normal_image, 1);
	EXPECT_EQ(bark.emissive_image, -1);
	EXPECT_EQ(model->materials[1].name, "1"); // unnamed: its index
	EXPECT_EQ(model->materials[1].alpha_mode, AlphaMode::Blend);
	EXPECT_EQ(model->part_materials, (std::vector<int>{1}));

	// An external image resolves against the model's folder, its URI decoded; an embedded one keeps its bytes.
	ASSERT_EQ(model->images.size(), 2U);
	EXPECT_EQ(std::filesystem::path(model->images[0].path), path.parent_path() / "textures" / "bark map.png");
	EXPECT_TRUE(model->images[0].bytes.empty());
	EXPECT_TRUE(model->images[1].path.empty());
	EXPECT_EQ(std::string(model->images[1].bytes.begin(), model->images[1].bytes.end()), "not really a png");
}

TEST(GltfImporter, ClipsHoldEachJointsChannelsWithTheirInterpolation) {
	GlbBuilder glb;
	const int positions = glb.Floats(kQuad, "VEC3");
	const int times = glb.Floats({0.0F, 0.5F, 2.0F}, "SCALAR");
	const int moves = glb.Floats({0, 0, 0, 0, 1, 0, 0, 2, 0}, "VEC3");
	const int turns = glb.Floats({0, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0}, "VEC4");
	const auto path = glb.Write(
		"clips.glb",
		R"("nodes":[{"mesh":0},{"name":"Hip"}],"meshes":[{"primitives":[{"attributes":{"POSITION":)"
			+ std::to_string(positions)
			+ R"(}}]}],)"
			  R"("animations":[{"name":"Hop","samplers":[)"
			  R"({"input":)"
			+ std::to_string(times)
			+ R"(,"output":)"
			+ std::to_string(moves)
			+ R"(,"interpolation":"STEP"},)"
			  R"({"input":)"
			+ std::to_string(times)
			+ R"(,"output":)"
			+ std::to_string(turns)
			+ R"(}],)"
			  R"("channels":[{"sampler":0,"target":{"node":1,"path":"translation"}},)"
			  R"({"sampler":1,"target":{"node":1,"path":"rotation"}}]}])"
	);
	const auto imported = ImportGltfClips(path.string());
	ASSERT_TRUE(imported.has_value()) << imported.error();

	ASSERT_EQ(imported->clips.size(), 1U);
	const auto& clip = imported->clips[0];
	EXPECT_EQ(clip.name, "Hop");
	EXPECT_FLOAT_EQ(clip.duration, 2.0F);
	ASSERT_EQ(clip.channels.size(), 2U);
	EXPECT_EQ(clip.channels[0].joint, "Hip");
	EXPECT_EQ(clip.channels[0].path, ChannelPath::Translation);
	EXPECT_EQ(clip.channels[0].interpolation, Interpolation::Step);
	EXPECT_EQ(clip.channels[0].times, (std::vector<float>{0.0F, 0.5F, 2.0F}));
	EXPECT_EQ(clip.channels[0].values[2], glm::vec4(0.0F, 2.0F, 0.0F, 0.0F));
	EXPECT_EQ(clip.channels[1].path, ChannelPath::Rotation);
	EXPECT_EQ(clip.channels[1].interpolation, Interpolation::Linear);
	EXPECT_EQ(clip.channels[1].values[1], glm::vec4(0.0F, 0.0F, 1.0F, 0.0F)); // xyzw
}

TEST(GltfImporter, SandboxsRobotImportsWholly) {
	const std::string path = std::string{SANDBOX_MODELS_DIR} + "/robot.glb";
	const auto model = ImportGltfModel(path);
	ASSERT_TRUE(model.has_value()) << model.error();
	EXPECT_TRUE(model->warnings.empty());

	// 14 meshes on 14 nodes, 19 primitives between them.
	EXPECT_EQ(model->parts.parts.size(), 19U);
	EXPECT_EQ(model->materials.size(), 3U);
	ASSERT_TRUE(model->mesh.skin.has_value());
	EXPECT_EQ(model->mesh.skin->joint_names.size(), 43U);
	EXPECT_TRUE(std::ranges::any_of(model->mesh.skin->joint_radii, [](const float r) { return r > 0.0F; }));

	const auto clips = ImportGltfClips(path);
	ASSERT_TRUE(clips.has_value()) << clips.error();
	EXPECT_EQ(clips->clips.size(), 14U);
	EXPECT_TRUE(std::ranges::all_of(clips->clips, [](const auto& clip) {
		return std::ranges::all_of(clip.channels, [](const auto& c) {
			return c.interpolation == Interpolation::Linear;
		});
	}));
}

} // namespace
