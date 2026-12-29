#pragma once

// The image tests' synthetic Frames: small RenderFrames built by hand, each showing one feature, with no world, game
// time or logic behind them, so a golden changes only when drawing does.

#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "engine/font/font.hpp"
#include "engine/render/render.hpp"

namespace render_images {

// One synthetic Frame and the images, meshes and fonts its Assets point at. RenderFrame::assets points into `images`,
// `meshes`, `mesh_parts` and `fonts`, so a GoldenFrame stays where it was made (MakeGoldenFrame hands out a pointer).
struct GoldenFrame {
	std::string name;
	uint32_t width{0};
	uint32_t height{0};
	engine::render::RenderFrame frame;
	std::deque<engine::assets::ImageData> images;
	std::deque<engine::assets::MeshAsset> meshes;
	std::deque<engine::assets::MeshParts> mesh_parts;
	std::deque<engine::font::FontMetrics> fonts;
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
// - mesh_overrides: one three-part model with its own part materials, drawn six times: as authored, then with each
//   entity override (color, albedo, double_sided, unlit, alpha_cutoff)
// - skinned_bend: one column skinned on two joints, drawn in its bind pose and then posed by the skinning pass with its
//   upper joint bent 60 degrees
// - sun_shadows: the sun's shadow map: a cutout's shadow with its holes, a posed column's bent shadow, a cube's on the
//   box under it, and one of a sphere out of view
// - spot_shadow: a spot light's shadows of a post, a sphere and a cube in the air, over a floor and up a wall
// - point_shadow: a lamp in an open-fronted room with something on each of its six sides, at a cube corner and an edge
// - shadow_pcf_edge: a cube's shadow from a map of few texels, so its filtered edge is wide
// - shadow_cascade_band: posts running away over a floor tinted by cascade, with the dithered bands between cascades
// - bright_edge: thin and small shapes lit far past white on a dark wall, 4x MSAA
// - false_color: the false-color exposure view of a ramp from -8 to +8 stops in half stops, in gray and in blue
// - pbr_spheres: spheres rougher from left to right, more metallic from bottom to top
// - normal_map: a dome in a normal map with the mesh's tangents (top) and without (bottom), on squares that are plain,
//   mirrored in the image, mirrored in the world, and seen from behind
// - orm_map: spheres striped in occlusion, roughness and metalness
// - emissive_map: a glowing checker at two strengths, and over an unlit color
// - bloom: emissive_map with the glow of a bloom of 0.2; every other golden draws without bloom
// - environment_gradient: a white sphere and cube under a blue sky and an orange ground, with no other light
// - environment_reflections: the pbr_spheres grid in light gray under a strong gradient, with no other light
// - environment_image: the same grid lit by assets/textures/environment/test_sky.hdr (make_test_sky.mjs)
// - environment_image_rotated: and with that image turned half around
// - sky_background: the test image as the sky behind a cube and a translucent cube, 4x MSAA
// - canvas2d: the 2D list's shapes, a tiled texture and a clip, the Canvas letterboxed at 2x into a wider window
// - text: the engine's font from its SDF atlas at four sizes, a label centered on a button by its measured width,
//   translucent text and clipped text, the Canvas letterboxed at 2x
[[nodiscard]] std::vector<std::string_view> GoldenNames();

// The Frame `name` names, or null for an unknown name.
[[nodiscard]] std::unique_ptr<GoldenFrame> MakeGoldenFrame(std::string_view name);

} // namespace render_images
