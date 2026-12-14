// The engine's surface shaders on Dawn's Null device (the WebGPU build only): every shaders.json entry compiles in
// every valid flag combination, and its pipeline builds on the fixed layouts, which a device with WebGPU's core limits
// accepts. A broken shader fails with its file:line, and the magenta fallback always builds.

#include <filesystem>
#include <fstream>
#include <string>

#include <gtest/gtest.h>

#include "engine/gfx/gfx.hpp"
#include "engine/gfx/shaders/shader_manifest.hpp"
#include "engine/gfx/shaders/surface_source.hpp"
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
	return "mask=" + std::to_string(variant.alpha_mask) + " unlit=" + std::to_string(variant.unlit)
		   + " own=" + std::to_string(variant.own_flags);
}

} // namespace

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
			const auto source = engine::gfx::ComposeSurfaceSource(kEngineShaders, kEngineShaders, entry, variant);
			ASSERT_TRUE(source) << source.error();
			engine::gfx::ShaderBuild shader(*gpu, *source, entry.path);
			ASSERT_EQ(Finish(*gpu, shader), BuildState::Ready) << testing::PrintToString(shader.Errors());

			for (const bool double_sided : {false, true}) {
				auto pipeline = engine::gfx::BuildSurfacePipeline(
					*gpu,
					layouts,
					shader.Module(),
					{.double_sided = double_sided},
					entry.path
				);
				EXPECT_EQ(Finish(*gpu, pipeline), BuildState::Ready);
			}
		}
	}
}

TEST(SurfaceShaders, ABrokenShaderFailsNamingItsFileAndLine) {
	auto gpu = engine::test::NullGpu();
	ASSERT_TRUE(gpu) << "no Null device";
	const test_support::TempDirectory dir("surface_shaders_broken");
	dir.Write("broken.wgsl", "fn surface(in: SurfaceIn) -> SurfaceOut {\n"
								  "\treturn no_such_function(in);\n"
								  "}\n");
	const engine::gfx::ManifestEntry entry{.path = "broken.wgsl"};
	const auto source = engine::gfx::ComposeSurfaceSource(kEngineShaders, dir.Path(), entry, {});
	ASSERT_TRUE(source) << source.error();

	engine::gfx::ShaderBuild shader(*gpu, *source, "broken.wgsl");

	ASSERT_EQ(Finish(*gpu, shader), BuildState::Failed);
	ASSERT_FALSE(shader.Errors().empty());
	const std::string where = (dir.Path() / "broken.wgsl").generic_string() + ":2:";
	EXPECT_EQ(shader.Errors().front().rfind(where, 0), 0U) << shader.Errors().front();
}

TEST(SurfaceShaders, TheFallbackBuilds) {
	auto gpu = engine::test::NullGpu();
	ASSERT_TRUE(gpu) << "no Null device";
	const auto layouts = engine::gfx::MakeSurfaceLayouts(gpu->device);
	engine::gfx::ShaderSource source;
	source.AppendText(engine::gfx::FallbackSurfaceWgsl(), "<fallback>");

	engine::gfx::ShaderBuild shader(*gpu, source, "fallback");
	ASSERT_EQ(Finish(*gpu, shader), BuildState::Ready) << testing::PrintToString(shader.Errors());
	auto pipeline = engine::gfx::BuildSurfacePipeline(*gpu, layouts, shader.Module(), {}, "fallback");

	EXPECT_EQ(Finish(*gpu, pipeline), BuildState::Ready);
}
