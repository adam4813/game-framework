// The WebGPU build's smoke test (ENGINE_RENDERER=webgpu only): Dawn links, and the exe starts from its build folder with
// every DLL it needs beside it (engine_copy_webgpu_runtime, cmake/WebGpuRuntime.cmake). A missing DLL fails before
// main on Windows, so ctest reports this test as failed rather than skipping it.
#include <gtest/gtest.h>

#include <webgpu/webgpu_cpp.h>

TEST(WebGpuInstance, DawnCreatesAnInstance) {
	const wgpu::Instance instance = wgpu::CreateInstance();

	EXPECT_NE(instance, nullptr);
}
