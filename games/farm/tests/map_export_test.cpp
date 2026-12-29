#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <fstream>

#include "farm/map_export.hpp"
#include "farm/world_gen.hpp"
#include "temp_directory.hpp"

using namespace game::farm;

TEST(MapExportTest, writes_a_nonempty_png) {
	const WorldData world = WorldGen::Generate(WorldGenParams{}, 1337);
	const test_support::TempDirectory dir{"farm_map_export_test"};
	std::filesystem::create_directories(dir.Path());
	const std::filesystem::path path = dir.Path() / "map.png";

	ASSERT_TRUE(WriteWorldImagePng(world, path.string(), 4));
	ASSERT_TRUE(std::filesystem::exists(path));
	EXPECT_GT(std::filesystem::file_size(path), 0u);

	// PNG magic number.
	std::array<char, 8> header{};
	{
		std::ifstream file(path, std::ios::binary);
		ASSERT_TRUE(file.read(header.data(), header.size()));
	}
	EXPECT_EQ(static_cast<unsigned char>(header[0]), 0x89);
	EXPECT_EQ(header[1], 'P');
	EXPECT_EQ(header[2], 'N');
	EXPECT_EQ(header[3], 'G');

	std::filesystem::remove(path);
}
