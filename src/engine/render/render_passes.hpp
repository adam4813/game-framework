#pragma once

#include <chrono>
#include <cstdint>
#include <span>
#include <vector>

#include <flecs.h>
#include <glm/glm.hpp>

#include "frustum.hpp"
#include "render_frame.hpp"
#include "render_stats.hpp"

// The Renderer's CPU half: what to draw in which pass, worked out from a RenderFrame by pure functions, so it is tested
// without a GPU (ADR 0010). The RaylibRenderer issues the draws.
namespace engine::render {

// The projection `view` is drawn with: the shape of its `proj` (field of view or size, and aspect), between the clip
// planes kClipNear and kClipFar.
[[nodiscard]] glm::mat4 DrawProjection(const View& view);

// DrawProjection with reversed depth for a [0, 1] depth range (WebGPU's): kClipNear lands on depth 1 and kClipFar on
// 0, so float depth keeps its precision far from the camera. Draw with a depth buffer cleared to 0 and the `greater`
// compare. x and y land where DrawProjection puts them.
[[nodiscard]] glm::mat4 ReversedZProjection(const View& view);

// Where a view's eye is and the way it looks, in world space.
struct ViewEye {
	glm::vec3 position{0.0F};
	glm::vec3 forward{0.0F, 0.0F, -1.0F};
};
[[nodiscard]] ViewEye EyeOf(const View& view);

// The RenderStats counter of batched draws of `shape` (batched_cubes and so on; batched_meshes for a Mesh).
[[nodiscard]] int& BatchedCount(RenderStats& stats, DrawShape shape);

// CPU milliseconds since `start`, for RenderStats' timings.
[[nodiscard]] inline double MillisecondsSince(const std::chrono::steady_clock::time_point start) {
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

// The directional light the lit shaders take ("first DirectionalLight wins"): the first Directional entry of `lights`,
// or one with a default DirectionalLight's fields when there is none.
[[nodiscard]] RenderLight MainDirectionalLight(std::span<const RenderLight> lights);

// How much a drawn item's bounding sphere grows before the cull test, so an item at the edge doesn't pop.
inline constexpr float kCullMargin = 1.1F;

// The Frame's draws sorted into the passes they are drawn in, as indices into RenderFrame::draws.
struct DrawPasses {
	// Opaque items drawn one at a time before the batch, in this order: wireframe model parts, skinned parts, then
	// runtime-mesh parts, each kind in Frame order.
	std::vector<uint32_t> direct;
	// Opaque shapes and model parts for the instanced batch, in Frame order.
	std::vector<uint32_t> batched;
	// Translucent items in SortTranslucent's order.
	std::vector<uint32_t> translucent;
	int culled{0}; // items left out because the view can't see them

	std::vector<flecs::entity_t> runtime_meshes; // scratch: the Frame's runtime mesh Assets, sorted
	std::vector<uint32_t> skinned;               // scratch
	std::vector<uint32_t> runtime;               // scratch
};

// Sorts the draws of `frame` into `out` for a view seen through `frustum` from `eye`. An item whose bounds (grown by
// kCullMargin) the frustum misses is culled, except a skinned one (its skins entry names an animation set), which raylib
// poses on its own.
void SplitDrawPasses(const RenderFrame& frame, const Frustum& frustum, glm::vec3 eye, DrawPasses& out);

// Orders `items` (indices into `draws`) back to front for one view seen from `eye`: by the distance to each item's
// bounds-sphere center, farthest first, ties by (entity, part). The Frame order never decides it, so a table move that
// reorders the extraction can't make overlapping items flicker.
void SortTranslucent(std::span<const DrawItem> draws, glm::vec3 eye, std::vector<uint32_t>& items);

} // namespace engine::render
