// The surface shaders on Dawn's Null device: every entry of every shaders.json (the engine's
// and each game's) compiles in every valid flag combination, and its pipeline builds on the fixed layouts and its
// generated material group, which a device with WebGPU's core limits accepts. A broken shader fails with its file:line, and the magenta fallback always builds.

#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "engine/gfx/gfx.hpp"
#include "null_gpu.hpp"
#include "temp_directory.hpp"

using engine::gfx::BuildState;
using engine::gfx::Gpu;

namespace {

const std::filesystem::path kEngineShaders{ENGINE_WGSL_DIR};
const std::filesystem::path kGamesDir{ENGINE_GAMES_DIR};
const std::filesystem::path kTestShaders{ENGINE_TEST_SHADERS_DIR}; // the scene equivalence fixture's

// Polls a build until it stops being Pending, or gives up.
template<typename Build>
BuildState Finish(const Gpu& gpu, Build& build) {
	for (int i = 0; i < engine::test::kMaxGpuWaits && build.Poll(gpu.instance) == BuildState::Pending; ++i) {
		gpu.instance.ProcessEvents();
	}
	return build.State();
}

std::string Describe(const engine::gfx::ShaderVariant& variant) {
	return "pass="
		   + std::to_string(static_cast<int>(variant.pass))
		   + " mask="
		   + std::to_string(variant.alpha_mask)
		   + " unlit="
		   + std::to_string(variant.unlit)
		   + " own="
		   + std::to_string(variant.own_flags);
}

} // namespace

// Every shaders.json the build carries: the engine's, the scene equivalence fixture's, and each game's under its own
// assets (a game out of the build, holding OUT_OF_BUILD.md, is skipped).
std::vector<std::filesystem::path> EveryManifest() {
	std::vector<std::filesystem::path> manifests{
		kEngineShaders / engine::gfx::kManifestFile,
		kTestShaders / engine::gfx::kManifestFile,
	};
	for (const auto& game : std::filesystem::directory_iterator(kGamesDir)) {
		const auto assets = game.path() / "assets";
		if (!std::filesystem::is_directory(assets) || std::filesystem::exists(game.path() / "OUT_OF_BUILD.md"))
			continue;
		for (const auto& file : std::filesystem::recursive_directory_iterator(assets)) {
			if (file.path().filename() == engine::gfx::kManifestFile) manifests.push_back(file.path());
		}
	}
	return manifests;
}

// Every entry of every manifest, in every combination: its surface compiles alone (pure: nothing but the contract, its
// material group and its flags in scope), its pass source compiles, and a pipeline builds on the fixed layouts and the
// material group generated from its entry, in every raster state.
TEST(SurfaceShaders, EveryManifestEntryCompilesInEveryCombination) {
	auto gpu = engine::test::NullGpu();
	ASSERT_TRUE(gpu) << "no Null device";
	const auto layouts = engine::gfx::MakeSurfaceLayouts(gpu->device);
	const auto manifests = EveryManifest();
	ASSERT_GE(manifests.size(), 3U) << "the engine's, the scene equivalence fixture's and the Sandbox's";

	for (const auto& manifest_path : manifests) {
		const auto manifest = engine::gfx::LoadShaderManifest(manifest_path);
		ASSERT_TRUE(manifest) << manifest.error();
		ASSERT_FALSE(manifest->shaders.empty()) << manifest_path;
		const auto shader_dir = manifest_path.parent_path();
		for (const auto& entry : manifest->shaders) {
			const auto material = engine::gfx::MakeMaterialLayout(gpu->device, layouts, entry);
			for (const auto& variant : engine::gfx::ValidVariants(entry)) {
				SCOPED_TRACE(manifest_path.generic_string() + " " + entry.path + " " + Describe(variant));
				const auto alone = engine::gfx::ComposeSurfaceAlone(kEngineShaders, shader_dir, entry, variant);
				ASSERT_TRUE(alone) << alone.error();
				engine::gfx::ShaderBuild pure(*gpu, *alone, entry.path);
				ASSERT_EQ(Finish(*gpu, pure), BuildState::Ready) << testing::PrintToString(pure.Errors());

				const auto source = engine::gfx::ComposeSurfaceSource(kEngineShaders, shader_dir, entry, variant);
				ASSERT_TRUE(source) << source.error();
				engine::gfx::ShaderBuild shader(*gpu, *source, entry.path);
				ASSERT_EQ(Finish(*gpu, shader), BuildState::Ready) << testing::PrintToString(shader.Errors());

				for (const bool double_sided : {false, true}) {
					for (const bool mirrored : {false, true}) {
						for (const uint32_t samples : {1U, 4U}) {
							const engine::gfx::SurfacePipelineKey key{
								.variant = variant,
								.raster = {.double_sided = double_sided, .mirrored = mirrored},
								.samples = samples,
							};
							auto pipeline = engine::gfx::BuildSurfacePipeline(
								*gpu,
								material.pipeline,
								shader.Module(),
								key,
								entry.path,
								engine::gfx::PipelineMode::Sync
							);
							EXPECT_EQ(Finish(*gpu, pipeline), BuildState::Ready) << samples;
						}
					}
				}
			}
		}
	}
}

// The most a material group may hold: 7 own textures without the PBR maps, beside group 1's 9 engine textures, is
// within the core limit of 16 sampled textures a stage.
TEST(SurfaceShaders, AShaderWithSevenOwnTexturesBuildsWithinCoreLimits) {
	auto gpu = engine::test::NullGpu();
	ASSERT_TRUE(gpu) << "no Null device";
	const test_support::TempDirectory dir("surface_shaders_seven");
	dir.Write(
		"seven.wgsl",
		"fn surface(in: SurfaceIn) -> SurfaceOut {\n"
		"\tvar out: SurfaceOut;\n"
		"\tout.albedo = textureSample(tex_a, samp_a, in.uv0).rgb + textureSample(tex_b, samp_b, in.uv0).rgb\n"
		"\t\t+ textureSample(tex_c, samp_c, in.uv0).rgb + textureSample(tex_d, samp_d, in.uv0).rgb\n"
		"\t\t+ textureSample(tex_e, samp_e, in.uv0).rgb + textureSample(tex_f, samp_f, in.uv0).rgb\n"
		"\t\t+ textureSample(tex_g, samp_g, in.uv0).rgb * material.gain;\n"
		"\tout.alpha = 1.0;\n"
		"\tout.coverage = 1.0;\n"
		"\tout.normal = in.normal;\n"
		"\tout.occlusion = 1.0;\n"
		"\treturn out;\n"
		"}\n"
	);
	const engine::gfx::ManifestEntry entry{
		.path = "seven.wgsl",
		.textures = {"a", "b", "c", "d", "e", "f", "g"},
		.params = {{.name = "gain", .offset = 20}},
		.pbr_maps = false,
	};
	const auto layouts = engine::gfx::MakeSurfaceLayouts(gpu->device);
	const auto material = engine::gfx::MakeMaterialLayout(gpu->device, layouts, entry);
	const auto source = engine::gfx::ComposeSurfaceSource(kEngineShaders, dir.Path(), entry, {});
	ASSERT_TRUE(source) << source.error();

	engine::gfx::ShaderBuild shader(*gpu, *source, entry.path);
	ASSERT_EQ(Finish(*gpu, shader), BuildState::Ready) << testing::PrintToString(shader.Errors());
	auto pipeline = engine::gfx::BuildSurfacePipeline(
		*gpu,
		material.pipeline,
		shader.Module(),
		{},
		entry.path,
		engine::gfx::PipelineMode::Sync
	);
	EXPECT_EQ(Finish(*gpu, pipeline), BuildState::Ready);
}

TEST(SurfaceShaders, ABrokenShaderFailsNamingItsFileAndLine) {
	auto gpu = engine::test::NullGpu();
	ASSERT_TRUE(gpu) << "no Null device";
	const test_support::TempDirectory dir("surface_shaders_broken");
	dir.Write(
		"broken.wgsl",
		"fn surface(in: SurfaceIn) -> SurfaceOut {\n"
		"\treturn no_such_function(in);\n"
		"}\n"
	);
	const engine::gfx::ManifestEntry entry{.path = "broken.wgsl"};
	const auto source = engine::gfx::ComposeSurfaceSource(kEngineShaders, dir.Path(), entry, {});
	ASSERT_TRUE(source) << source.error();

	engine::gfx::ShaderBuild shader(*gpu, *source, "broken.wgsl");

	ASSERT_EQ(Finish(*gpu, shader), BuildState::Failed);
	ASSERT_FALSE(shader.Errors().empty());
	const std::string where = (dir.Path() / "broken.wgsl").generic_string() + ":2:";
	EXPECT_EQ(shader.Errors().front().rfind(where, 0), 0U) << shader.Errors().front();
}

TEST(SurfaceShaders, ASurfaceReadingTheCameraIsNotPure) {
	auto gpu = engine::test::NullGpu();
	ASSERT_TRUE(gpu) << "no Null device";
	const test_support::TempDirectory dir("surface_shaders_impure");
	dir.Write(
		"impure.wgsl",
		"fn surface(in: SurfaceIn) -> SurfaceOut {\n"
		"\tvar out = standard_surface(in);\n"
		"\tout.albedo = frame.eye.xyz;\n"
		"\treturn out;\n"
		"}\n"
	);
	const engine::gfx::ManifestEntry entry{.path = "impure.wgsl"};

	const auto in_pass = engine::gfx::ComposeSurfaceSource(kEngineShaders, dir.Path(), entry, {});
	const auto alone = engine::gfx::ComposeSurfaceAlone(kEngineShaders, dir.Path(), entry, {});
	ASSERT_TRUE(in_pass) << in_pass.error();
	ASSERT_TRUE(alone) << alone.error();

	engine::gfx::ShaderBuild compiled_in_pass(*gpu, *in_pass, "impure.wgsl");
	engine::gfx::ShaderBuild compiled_alone(*gpu, *alone, "impure.wgsl");
	EXPECT_EQ(Finish(*gpu, compiled_in_pass), BuildState::Ready) << "the camera is in scope in a pass";
	ASSERT_EQ(Finish(*gpu, compiled_alone), BuildState::Failed);
	const std::string where = (dir.Path() / "impure.wgsl").generic_string() + ":3:";
	EXPECT_EQ(compiled_alone.Errors().front().rfind(where, 0), 0U) << compiled_alone.Errors().front();
}

TEST(SurfaceShaders, TheFallbackBuilds) {
	auto gpu = engine::test::NullGpu();
	ASSERT_TRUE(gpu) << "no Null device";
	const auto layouts = engine::gfx::MakeSurfaceLayouts(gpu->device);
	engine::gfx::ShaderSource source;
	source.AppendText(engine::gfx::FallbackSurfaceWgsl(), "<fallback>");

	engine::gfx::ShaderBuild shader(*gpu, source, "fallback");
	ASSERT_EQ(Finish(*gpu, shader), BuildState::Ready) << testing::PrintToString(shader.Errors());
	auto pipeline = engine::gfx::BuildSurfacePipeline(
		*gpu,
		layouts.pipeline,
		shader.Module(),
		{},
		"fallback",
		engine::gfx::PipelineMode::Sync
	);

	EXPECT_EQ(Finish(*gpu, pipeline), BuildState::Ready);
}

// The Renderer's own steps, beside the surface shaders: the 3D lines, the output step, the skinning pass, the environment
// filter and the 2D list.
TEST(SurfaceShaders, TheStepShadersCompile) {
	auto gpu = engine::test::NullGpu();
	ASSERT_TRUE(gpu) << "no Null device";
	for (const auto* file :
		 {engine::gfx::kLinesShaderFile,
		  engine::gfx::kOutputShaderFile,
		  engine::gfx::kSkinningShaderFile,
		  engine::gfx::kEnvironmentShaderFile,
		  engine::gfx::kSkyShaderFile,
		  engine::gfx::kBloomShaderFile,
		  engine::gfx::kShadowAtlasViewShaderFile,
		  engine::gfx::kShadowClearShaderFile,
		  engine::gfx::kCanvasShaderFile}) {
		SCOPED_TRACE(file);
		engine::gfx::ShaderSource source;
		const auto loaded = source.AppendFile(kEngineShaders / file);
		ASSERT_TRUE(loaded) << loaded.error();
		engine::gfx::ShaderBuild shader(*gpu, source, file);
		EXPECT_EQ(Finish(*gpu, shader), BuildState::Ready) << testing::PrintToString(shader.Errors());
	}
}

// The shadow lookup needs nothing of a fragment: a compute pass reads the same maps through the same bind groups.
TEST(SurfaceShaders, AComputePassCanAskForShadows) {
	auto gpu = engine::test::NullGpu();
	ASSERT_TRUE(gpu) << "no Null device";
	const auto layouts = engine::gfx::MakeSurfaceLayouts(gpu->device);
	engine::gfx::ShaderSource source;
	for (const auto* file : {"bindings.wgsl", "shadows.wgsl"}) {
		const auto loaded = source.AppendFile(kEngineShaders / file);
		ASSERT_TRUE(loaded) << loaded.error();
	}
	source.AppendText(
		R"(@group(2) @binding(0) var<storage, read_write> lit: array<f32>;
@compute @workgroup_size(1)
fn cs_main(@builtin(global_invocation_id) id: vec3u) {
	lit[id.x] = sun_shadow(vec3f(id), vec3f(0.0, 1.0, 0.0), 0.0).lit;
	lit[id.y] = local_shadow(id.y + cube_face(vec3f(id)), vec3f(id), vec3f(0.0, 1.0, 0.0)).lit;
}
)",
		"<probe>"
	);
	engine::gfx::ShaderBuild shader(*gpu, source, "probe");
	ASSERT_EQ(Finish(*gpu, shader), BuildState::Ready) << testing::PrintToString(shader.Errors());

	wgpu::BindGroupLayoutEntry result;
	result.binding = 0;
	result.visibility = wgpu::ShaderStage::Compute;
	result.buffer.type = wgpu::BufferBindingType::Storage;
	const wgpu::BindGroupLayoutDescriptor group{.entryCount = 1, .entries = &result};
	const std::array groups{layouts.frame, layouts.pass, gpu->device.CreateBindGroupLayout(&group)};
	const wgpu::PipelineLayoutDescriptor layout{
		.bindGroupLayoutCount = groups.size(),
		.bindGroupLayouts = groups.data(),
	};
	wgpu::ComputePipelineDescriptor descriptor;
	descriptor.layout = gpu->device.CreatePipelineLayout(&layout);
	descriptor.compute.module = shader.Module();
	descriptor.compute.entryPoint = "cs_main";
	gpu->device.PushErrorScope(wgpu::ErrorFilter::Validation);
	const auto pipeline = gpu->device.CreateComputePipeline(&descriptor);
	bool done = false;
	std::string error;
	gpu->device.PopErrorScope(
		wgpu::CallbackMode::AllowProcessEvents,
		[&](wgpu::PopErrorScopeStatus, wgpu::ErrorType, const wgpu::StringView message) {
			done = true;
			error = std::string(std::string_view(message));
		}
	);
	for (int i = 0; i < engine::test::kMaxGpuWaits && !done; ++i) {
		gpu->instance.ProcessEvents();
	}
	EXPECT_TRUE(done);
	EXPECT_EQ(error, "");
}

TEST(SurfaceShaders, AnAsyncPipelineIsUsableOnceReady) {
	auto gpu = engine::test::NullGpu();
	ASSERT_TRUE(gpu) << "no Null device";
	const auto layouts = engine::gfx::MakeSurfaceLayouts(gpu->device);
	engine::gfx::ShaderSource source;
	source.AppendText(engine::gfx::FallbackSurfaceWgsl(), "<fallback>");
	engine::gfx::ShaderBuild shader(*gpu, source, "fallback");
	ASSERT_EQ(Finish(*gpu, shader), BuildState::Ready) << testing::PrintToString(shader.Errors());

	auto pipeline = engine::gfx::BuildSurfacePipeline(
		*gpu,
		layouts.pipeline,
		shader.Module(),
		{.variant = {.pass = engine::gfx::PassKind::Translucent}, .samples = 4},
		"fallback",
		engine::gfx::PipelineMode::Async
	);

	ASSERT_EQ(Finish(*gpu, pipeline), BuildState::Ready);
	EXPECT_TRUE(pipeline.Usable());
	EXPECT_TRUE(pipeline.Pipeline());
}
