// The WebGPU build's smoke test (ENGINE_RENDERER=webgpu only): Dawn links, and the exe starts from its build folder with
// every DLL it needs beside it (engine_copy_webgpu_runtime, cmake/WebGpuRuntime.cmake). On Windows a missing DLL stops
// the exe before main, so the build fails at test discovery, which runs the exe after linking.
#include <gtest/gtest.h>

#include <webgpu/webgpu_cpp.h>

TEST(WebGpuInstance, DawnCreatesAnInstance) {
	const wgpu::Instance instance = wgpu::CreateInstance();

	EXPECT_NE(instance, nullptr);
}
