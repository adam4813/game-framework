#pragma once

// The image tests' synthetic Frames: small RenderFrames built by hand, each showing one feature, with no world, game
// time or logic behind them, so a golden changes only when drawing does.

#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "engine/render/render.hpp"

namespace render_images {

// One synthetic Frame and the images its textures point at. RenderFrame::assets points into `images`, so a
// GoldenFrame stays where it was made (MakeGoldenFrame hands out a pointer).
struct GoldenFrame {
	std::string name;
	uint32_t width{0};
	uint32_t height{0};
	engine::render::RenderFrame frame;
	std::deque<engine::assets::ImageData> images;
	// Whether each adapter has its own golden (`<name>.<adapter>.png`) rather than sharing `<name>.png`: only for a
	// feature whose pixels the adapters are allowed to place differently.
	bool per_adapter{false};

	GoldenFrame() = default;
	GoldenFrame(const GoldenFrame&) = delete;
	GoldenFrame& operator=(const GoldenFrame&) = delete;
};

// Every golden's name, which is also its PNG's under the goldens folder:
// - rough: the tolerance measurement's Frame, which mixes filtering, MSAA edges and derivatives (mip selection)
// - depth_msaa_edges: two interpenetrating cubes and a thin pole over a floor, 4x MSAA
// - texture_filtering: one checker magnified with nearest and with linear filtering
// - derivatives_normals: a mipmapped checker floor running into the distance, a lit sphere and capsule
// - translucent_order: three overlapping translucent cubes in front of an opaque one, listed front to back
// - lines: a floor grid, lines through a cube (hidden inside it) and a half-transparent line; a golden per adapter
[[nodiscard]] std::vector<std::string_view> GoldenNames();

// The Frame `name` names, or null for an unknown name.
[[nodiscard]] std::unique_ptr<GoldenFrame> MakeGoldenFrame(std::string_view name);

} // namespace render_images
