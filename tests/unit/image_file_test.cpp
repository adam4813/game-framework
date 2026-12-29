// Image files decoded on the CPU: every format the engine reads, from memory (a glTF's embedded image) and from a file.
// The images are written by the test, so no asset is committed.

#include <cstdint>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "engine/assets/image_file.hpp"
#include "temp_directory.hpp"

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

using engine::assets::DecodeImageBytes;
using engine::assets::DecodeImageFile;

namespace {

constexpr int kWidth = 2;
constexpr int kHeight = 1;

// One translucent red pixel, then an opaque blue one.
const std::vector<uint8_t> kRgba{255, 0, 0, 128, 0, 0, 255, 255};
// Two green pixels without alpha: one color, so JPEG's loss stays small.
const std::vector<uint8_t> kGreenRgb{0, 200, 0, 0, 200, 0};

void Append(void* out, void* data, const int size) {
	const auto* bytes = static_cast<const uint8_t*>(data);
	static_cast<std::vector<uint8_t>*>(out)->insert(
		static_cast<std::vector<uint8_t>*>(out)->end(),
		bytes,
		bytes + size
	);
}

std::vector<uint8_t> Png() {
	std::vector<uint8_t> file;
	stbi_write_png_to_func(Append, &file, kWidth, kHeight, 4, kRgba.data(), 0);
	return file;
}

TEST(ImageFile, APngKeepsEveryPixelAndItsAlpha) {
	const auto image = DecodeImageBytes(Png());

	ASSERT_TRUE(image);
	EXPECT_EQ(image->width, kWidth);
	EXPECT_EQ(image->height, kHeight);
	EXPECT_EQ(image->rgba, kRgba);
}

TEST(ImageFile, ATgaKeepsItsAlpha) {
	std::vector<uint8_t> file;
	stbi_write_tga_to_func(Append, &file, kWidth, kHeight, 4, kRgba.data());

	const auto image = DecodeImageBytes(file);

	ASSERT_TRUE(image);
	EXPECT_EQ(image->rgba, kRgba);
}

TEST(ImageFile, AnImageWithoutAlphaIsOpaque) {
	std::vector<uint8_t> file;
	stbi_write_bmp_to_func(Append, &file, kWidth, kHeight, 3, kGreenRgb.data());

	const auto image = DecodeImageBytes(file);

	ASSERT_TRUE(image);
	EXPECT_EQ(image->rgba, (std::vector<uint8_t>{0, 200, 0, 255, 0, 200, 0, 255}));
}

TEST(ImageFile, AJpegIsTakenByItsBytes) {
	std::vector<uint8_t> file;
	stbi_write_jpg_to_func(Append, &file, kWidth, kHeight, 3, kGreenRgb.data(), 100);

	const auto image = DecodeImageBytes(file);

	ASSERT_TRUE(image);
	EXPECT_EQ(image->width, kWidth);
	ASSERT_EQ(image->rgba.size(), 8U);
	EXPECT_NEAR(image->rgba[1], 200, 4);
	EXPECT_EQ(image->rgba[3], 255);
}

TEST(ImageFile, AGifIsRead) {
	// The smallest GIF: one pixel in the first of two palette colors, {10, 20, 30} (stb_image_write writes no GIF).
	const std::vector<uint8_t> file{'G', 'I',  'F', '8', '9', 'a', 1, 0, 1, 0, 0x80, 0, 0, 10,   20, 30, 0,   0,
									0,   0x2C, 0,   0,   0,   0,   1, 0, 1, 0, 0,    2, 2, 0x44, 1,  0,  0x3B};

	const auto image = DecodeImageBytes(file);

	ASSERT_TRUE(image);
	EXPECT_EQ(image->rgba, (std::vector<uint8_t>{10, 20, 30, 255}));
}

TEST(ImageFile, AnHdrKeepsItsLightUpToTheBrightestTheGpuHolds) {
	const std::vector<float> light{0.25F, 1.5F, 40.0F, 1e9F, 0.0F, 2.0F};
	std::vector<uint8_t> file;
	stbi_write_hdr_to_func(Append, &file, kWidth, kHeight, 3, light.data());

	const auto image = DecodeImageBytes(file);

	ASSERT_TRUE(image);
	EXPECT_EQ(image->width, kWidth);
	EXPECT_EQ(image->height, kHeight);
	EXPECT_TRUE(image->rgba.empty());
	ASSERT_EQ(image->light.size(), 2U);
	EXPECT_NEAR(image->light[0].r, 0.25F, 0.25F); // the blue it shares an exponent with is 160 times as bright
	EXPECT_NEAR(image->light[0].b, 40.0F, 0.3F);
	EXPECT_EQ(image->light[1].r, engine::assets::kBrightestLight);
}

TEST(ImageFile, AnUncompressedHdrIsReadRowByRow) {
	constexpr int kColumns = 8; // the narrowest a compressed one can be
	constexpr int kRows = 3;
	const std::string header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 3 +X 8\n";
	std::vector<uint8_t> file{header.begin(), header.end()};
	for (int i = 0; i < kColumns * kRows; ++i) {
		file.insert(file.end(), {static_cast<uint8_t>(128 + i), 64, 0, 129}); // 129: 128 is a channel of 1
	}

	const auto image = DecodeImageBytes(file);

	ASSERT_TRUE(image);
	EXPECT_EQ(image->width, kColumns);
	EXPECT_EQ(image->height, kRows);
	ASSERT_EQ(image->light.size(), static_cast<size_t>(kColumns * kRows));
	for (int i = 0; i < kColumns * kRows; ++i) {
		const glm::vec3 expected{static_cast<float>(128 + i) / 128.0F, 0.5F, 0.0F};
		EXPECT_EQ(image->light[static_cast<size_t>(i)], expected) << "texel " << i;
	}

	file.pop_back(); // cut short
	EXPECT_FALSE(DecodeImageBytes(file));
}

TEST(ImageFile, AFileIsReadFromDisk) {
	const test_support::TempDirectory dir{"image_file_test"};
	const std::vector<uint8_t> png = Png();
	dir.Write("pixels.png", std::string{png.begin(), png.end()});

	const auto image = DecodeImageFile(dir.Path("pixels.png"));

	ASSERT_TRUE(image);
	EXPECT_EQ(image->rgba, kRgba);
}

TEST(ImageFile, WhatCantBeDecodedIsEmpty) {
	EXPECT_FALSE(DecodeImageFile(""));
	EXPECT_FALSE(DecodeImageFile("does/not/exist.png"));
	EXPECT_FALSE(DecodeImageBytes({}));
	EXPECT_FALSE(DecodeImageBytes(std::vector<uint8_t>{'n', 'o', 'p', 'e'}));
	std::vector<uint8_t> cut = Png();
	cut.resize(cut.size() / 2);
	EXPECT_FALSE(DecodeImageBytes(cut));
}

} // namespace
