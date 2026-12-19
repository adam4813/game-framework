// Which adapter the desktop WebGPU build starts on, from the adapters Dawn offered: a hardware GPU first, else WARP or
// lavapipe (picked by backend and ID, offered to the player as a slow mode), else none.
#include <gtest/gtest.h>

#include <vector>

#include "engine/gfx/startup/startup.hpp"

using engine::gfx::AdapterCandidate;
using engine::gfx::AdapterChoice;
using engine::gfx::ChooseAdapter;
using engine::gfx::GpuBackend;

namespace {

// The IDs the adapters report (tests/render_images/test_gpu.cpp asserts the same ones on CI's software adapters).
const AdapterCandidate kNvidia{
	.backend = GpuBackend::D3D12,
	.cpu = false,
	.vendor_id = 0x10DE,
	.device_id = 0x2684,
	.name = "NVIDIA GeForce RTX 4090"
};
const AdapterCandidate kWarp{
	.backend = GpuBackend::D3D12,
	.cpu = true,
	.vendor_id = 0x1414,
	.device_id = 0x008C,
	.name = "Microsoft Basic Render Driver"
};
const AdapterCandidate kLavapipe{
	.backend = GpuBackend::Vulkan,
	.cpu = true,
	.vendor_id = 0x10005,
	.device_id = 0,
	.name = "llvmpipe (LLVM 17.0.6, 256 bits)"
};
const AdapterCandidate kSwiftShader{
	.backend = GpuBackend::Vulkan,
	.cpu = true,
	.vendor_id = 0x1AE0,
	.device_id = 0xC0DE,
	.name = "SwiftShader Device (Subzero)"
};

} // namespace

TEST(AdapterChoiceTest, AHardwareGpuIsPreferredOverASoftwareAdapterListedFirst) {
	const std::vector adapters{kWarp, kNvidia};

	const AdapterChoice choice = ChooseAdapter(adapters);

	EXPECT_EQ(choice.kind, AdapterChoice::Kind::Hardware);
	EXPECT_EQ(choice.index, 1U);
}

TEST(AdapterChoiceTest, WithoutHardwareWarpIsOfferedAsSoftware) {
	const std::vector adapters{kWarp};

	const AdapterChoice choice = ChooseAdapter(adapters);

	EXPECT_EQ(choice.kind, AdapterChoice::Kind::Software);
	EXPECT_EQ(choice.index, 0U);
}

TEST(AdapterChoiceTest, WithoutHardwareLavapipeIsOfferedAsSoftware) {
	const std::vector adapters{kSwiftShader, kLavapipe};

	const AdapterChoice choice = ChooseAdapter(adapters);

	EXPECT_EQ(choice.kind, AdapterChoice::Kind::Software);
	EXPECT_EQ(choice.index, 1U);
}

TEST(AdapterChoiceTest, WarpsIdsOnVulkanAreNotWarp) {
	AdapterCandidate impostor = kWarp;
	impostor.backend = GpuBackend::Vulkan;
	const std::vector adapters{impostor};

	EXPECT_EQ(ChooseAdapter(adapters).kind, AdapterChoice::Kind::None);
}

TEST(AdapterChoiceTest, ASoftwareAdapterThatDoesNotSayItRunsOnTheCpuIsStillSoftware) {
	AdapterCandidate warp = kWarp;
	warp.cpu = false;
	const std::vector adapters{warp};

	EXPECT_EQ(ChooseAdapter(adapters).kind, AdapterChoice::Kind::Software);
}

TEST(AdapterChoiceTest, OtherCpuAdaptersAreNeitherHardwareNorOffered) {
	const std::vector adapters{kSwiftShader};

	EXPECT_EQ(ChooseAdapter(adapters).kind, AdapterChoice::Kind::None);
}

TEST(AdapterChoiceTest, NoAdaptersIsNone) {
	EXPECT_EQ(ChooseAdapter({}).kind, AdapterChoice::Kind::None);
}
