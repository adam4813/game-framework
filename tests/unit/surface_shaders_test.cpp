// The engine's surface shaders on Dawn's Null device (the WebGPU build only): every shaders.json entry compiles in
// every valid flag combination, and its pipeline builds on the fixed layouts, which a device with WebGPU's core limits
// accepts. A broken shader fails with its file:line, and the magenta fallback always builds.

#include <filesystem>
#include <fstream>
#include <string>

#include <gtest/gtest.h>

#include "engine/gfx/gfx.hpp"
#include "null_gpu.hpp"
#include "temp_directory.hpp"

using engine::gfx::BuildState;
using engine::gfx::Gpu;

namespace {

const std::filesystem::path kEngineShaders{ENGINE_WGSL_DIR};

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

// Every entry, in every combination: its surface compiles alone (pure: nothing but the contract, its material and its
// flags in scope), its pass source compiles, and a pipeline builds on the fixed layouts in every raster state.
TEST(SurfaceShaders, EveryManifestEntryCompilesInEveryCombination) {
	auto gpu = engine::test::NullGpu();
	ASSERT_TRUE(gpu) << "no Null device";
	const auto manifest = engine::gfx::LoadShaderManifest(kEngineShaders / engine::gfx::kManifestFile);
	ASSERT_TRUE(manifest) << manifest.error();
	ASSERT_FALSE(manifest->shaders.empty());
	const auto layouts = engine::gfx::MakeSurfaceLayouts(gpu->device);

	for (const auto& entry : manifest->shaders) {
		for (const auto& variant : engine::gfx::ValidVariants(entry)) {
			SCOPED_TRACE(entry.path + " " + Describe(variant));
			const auto alone = engine::gfx::ComposeSurfaceAlone(kEngineShaders, kEngineShaders, entry, variant);
			ASSERT_TRUE(alone) << alone.error();
			engine::gfx::ShaderBuild pure(*gpu, *alone, entry.path);
			ASSERT_EQ(Finish(*gpu, pure), BuildState::Ready) << testing::PrintToString(pure.Errors());

			const auto source = engine::gfx::ComposeSurfaceSource(kEngineShaders, kEngineShaders, entry, variant);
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
							layouts,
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
		layouts,
		shader.Module(),
		{},
		"fallback",
		engine::gfx::PipelineMode::Sync
	);

	EXPECT_EQ(Finish(*gpu, pipeline), BuildState::Ready);
}

// The Renderer's own steps, beside the surface shaders: the 3D lines, the output step, the skinning pass and the 2D list.
TEST(SurfaceShaders, TheStepShadersCompile) {
	auto gpu = engine::test::NullGpu();
	ASSERT_TRUE(gpu) << "no Null device";
	for (const auto* file :
		 {engine::gfx::kLinesShaderFile,
		  engine::gfx::kOutputShaderFile,
		  engine::gfx::kSkinningShaderFile,
		  engine::gfx::kCanvasShaderFile}) {
		SCOPED_TRACE(file);
		engine::gfx::ShaderSource source;
		const auto loaded = source.AppendFile(kEngineShaders / file);
		ASSERT_TRUE(loaded) << loaded.error();
		engine::gfx::ShaderBuild shader(*gpu, source, file);
		EXPECT_EQ(Finish(*gpu, shader), BuildState::Ready) << testing::PrintToString(shader.Errors());
	}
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
		layouts,
		shader.Module(),
		{.variant = {.pass = engine::gfx::PassKind::Translucent}, .samples = 4},
		"fallback",
		engine::gfx::PipelineMode::Async
	);

	ASSERT_EQ(Finish(*gpu, pipeline), BuildState::Ready);
	EXPECT_TRUE(pipeline.Usable());
	EXPECT_TRUE(pipeline.Pipeline());
}
