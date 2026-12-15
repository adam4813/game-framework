#pragma once

// Golden-image comparison for the image tests: RGBA8 images, a tolerance, and the diff a reviewer looks at.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace render_images {

// RGBA8 pixels, row by row from the top: width * height * 4 bytes.
struct Image {
	int width{0};
	int height{0};
	std::vector<uint8_t> rgba;

	bool operator==(const Image&) const = default;
};

// How far an image may stray from its golden and still match it. A pixel is over the tolerance when any of its four
// channels differs by more than `channel`; the image matches while the share of pixels over it is at most `share`.
struct Tolerance {
	int channel{0};
	double share{0.0};
};

// What a comparison found. `max_channel` is the largest channel difference anywhere; `over` counts the pixels over the
// tolerance's channel difference. `diff` shows where they differ: pixels over the tolerance red, pixels that differ
// within it yellow, the rest the golden in faint grey. A size mismatch leaves `diff` empty and fails.
struct Comparison {
	bool same_size{false};
	int max_channel{0};
	int64_t over{0};
	int64_t pixels{0};
	Image diff;

	[[nodiscard]] double OverShare() const {
		return pixels == 0 ? 1.0 : static_cast<double>(over) / static_cast<double>(pixels);
	}
	[[nodiscard]] bool Matches(const Tolerance& tolerance) const { return same_size && OverShare() <= tolerance.share; }
};

[[nodiscard]] Comparison Compare(const Image& actual, const Image& golden, const Tolerance& tolerance);

// The fraction of pixels brighter than black: any of r, g or b above `threshold`.
[[nodiscard]] double LitShare(const Image& image, int threshold);

// PNG files. ReadPng is empty when the file is missing or isn't an image; WritePng makes the parent folders and returns
// whether it wrote.
[[nodiscard]] std::optional<Image> ReadPng(const std::filesystem::path& path);
bool WritePng(const std::filesystem::path& path, const Image& image);

} // namespace render_images
