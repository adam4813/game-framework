#include "raylib_renderer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <spdlog/spdlog.h>

#include "engine/assets/assets.hpp"
#include "engine/platform/raylib/raylib_canvas.hpp"
#include "engine/platform/raylib/rl_imgui.hpp"
#include "engine/profiling/profiling.hpp"
#include "engine/render/frustum.hpp"
#include "engine/render/light_clusters.hpp"
#include "raylib_gpu.hpp"

#include <rlgl.h>

namespace engine::render {

namespace {

const std::string& PathOf(const FrameAsset& asset) {
	static const std::string kNone;
	return asset.path != nullptr ? *asset.path : kNone;
}

glm::mat4 Scaled(const glm::mat4& transform, const glm::vec3 size) {
	return transform * glm::scale(glm::mat4(1.0F), size);
}

// Calls `fn(UnitMesh, model matrix)` for each unit primitive `item`'s shape draws as: one, or three for a capsule (the
// cylinder body, base at y = 0 so shifted down half its height, and two spheres). False, calling nothing, for a Mesh.
template<typename Fn>
bool ForEachShapePart(const DrawItem& item, Fn&& fn) {
	const glm::mat4& t = item.transform;
	const glm::vec3 size = item.shape_size;
	switch (item.shape) {
	case DrawShape::Cube: fn(kCubeMesh, Scaled(t, size)); return true;
	case DrawShape::Sphere: fn(kSphereMesh, Scaled(t, size)); return true;
	case DrawShape::Quad: fn(kPlaneMesh, Scaled(t, {size.x, 1.0F, size.z})); return true;
	case DrawShape::Capsule:
	{
		const float radius = size.x;
		const float height = size.y;
		const glm::mat4 up = glm::translate(t, {0.0F, height * 0.5F, 0.0F});
		const glm::mat4 down = glm::translate(t, {0.0F, -height * 0.5F, 0.0F});
		fn(kCylinderMesh, Scaled(down, {radius, height, radius}));
		fn(kSphereMesh, Scaled(up, glm::vec3(radius)));
		fn(kSphereMesh, Scaled(down, glm::vec3(radius)));
		return true;
	}
	case DrawShape::Mesh: return false;
	}
	return false;
}

// The RenderStats counter of batched draws of `shape`.
int& BatchedCount(RenderStats& stats, const DrawShape shape) {
	switch (shape) {
	case DrawShape::Cube: return stats.batched_cubes;
	case DrawShape::Sphere: return stats.batched_spheres;
	case DrawShape::Quad: return stats.batched_quads;
	case DrawShape::Capsule: return stats.batched_capsules;
	case DrawShape::Mesh: break;
	}
	return stats.batched_meshes;
}

Color ToRay(const core::Rgba& c) { return Color{.r = c.r, .g = c.g, .b = c.b, .a = c.a}; }

Vector3 ToRay(const glm::vec3& v) { return Vector3{.x = v.x, .y = v.y, .z = v.z}; }

double MillisecondsSince(const std::chrono::steady_clock::time_point start) {
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

} // namespace

RaylibRenderer::RaylibRenderer() : gpu_(std::make_unique<RaylibGpu>()) {}

RaylibRenderer::~RaylibRenderer() {
	textures_.Clear([this](const TextureEntry& t) { gpu_->UnloadTexture(t.handle); });
	meshes_.Clear([this](const MeshEntry& m) {
		gpu_->UnloadModel(m.model);
		gpu_->UnloadRuntimeMesh(m.runtime);
	});
	animationSets_.Clear([this](const int set) { gpu_->UnloadAnimationSet(set); });
	fonts_.Clear([this](const int font) { gpu_->UnloadFont(font); });
}

void RaylibRenderer::SyncAssets(const RenderFrame& frame) {
	profiling::Zone _zone{"Renderer::SyncAssets"};
	RaylibGpu& gpu = *gpu_;
	const auto image_of = [](const FrameAsset& asset) -> const assets::ImageData& {
		return *static_cast<const assets::ImageData*>(asset.data);
	};
	const auto upload_image = [&gpu](const assets::ImageData& image) {
		return TextureEntry{
			.handle = gpu.UploadImage(image),
			.width = image.width,
			.height = image.height,
			.sampler = image.sampler,
		};
	};
	textures_.Sync(
		frame.assets,
		assets::AssetType::Texture,
		[&](const FrameAsset& asset) { return upload_image(image_of(asset)); },
		[&](const FrameAsset& asset, TextureEntry& entry) {
			const assets::ImageData& image = image_of(asset);
			const bool same_shape =
				entry.width == image.width && entry.height == image.height && entry.sampler == image.sampler;
			if (entry.handle >= 0 && same_shape && !image.rgba.empty()) {
				gpu.UpdateImage(entry.handle, image);
				return;
			}
			gpu.UnloadTexture(entry.handle);
			entry = upload_image(image);
		},
		[&](const TextureEntry& entry) { gpu.UnloadTexture(entry.handle); },
		[&](const FrameAsset& asset, const TextureEntry& entry) {
			const assets::ImageData& image = image_of(asset);
			return entry.sampler != image.sampler || entry.width != image.width || entry.height != image.height;
		}
	);
	// A new version of a runtime mesh rewrites its colors and UVs; of a model file, an animation set or a font, it loads
	// the file again.
	meshes_.Sync(
		frame.assets,
		assets::AssetType::Mesh,
		[&](const FrameAsset& asset) {
			if (asset.data != nullptr) {
				return MeshEntry{.runtime = gpu.UploadRuntimeMesh(*static_cast<const assets::MeshData*>(asset.data))};
			}
			return MeshEntry{.model = gpu.LoadModelFile(PathOf(asset))};
		},
		[&](const FrameAsset& asset, MeshEntry& entry) {
			if (asset.data != nullptr) {
				gpu.UpdateRuntimeMesh(entry.runtime, *static_cast<const assets::MeshData*>(asset.data));
				return;
			}
			gpu.UnloadModel(entry.model);
			entry.model = gpu.LoadModelFile(PathOf(asset));
		},
		[&](const MeshEntry& entry) {
			gpu.UnloadModel(entry.model);
			gpu.UnloadRuntimeMesh(entry.runtime);
		}
	);
	animationSets_.Sync(
		frame.assets,
		assets::AssetType::Animation,
		[&](const FrameAsset& asset) { return gpu.LoadAnimationSet(PathOf(asset)); },
		[&](const FrameAsset& asset, int& set) {
			gpu.UnloadAnimationSet(set);
			set = gpu.LoadAnimationSet(PathOf(asset));
		},
		[&](const int set) { gpu.UnloadAnimationSet(set); }
	);
	const auto load_font = [&gpu](const FrameAsset& asset) {
		return asset.path != nullptr ? gpu.LoadFontFile(*asset.path) : -1;
	};
	fonts_.Sync(
		frame.assets,
		assets::AssetType::Font,
		load_font,
		[&](const FrameAsset& asset, int& font) {
			gpu.UnloadFont(font);
			font = load_font(asset);
		},
		[&](const int font) { gpu.UnloadFont(font); }
	);
}

DrawMaterial RaylibRenderer::MaterialOf(const RenderFrame& frame, const DrawItem& item) const {
	if (item.material >= frame.materials.size()) return {};
	const RenderMaterial& source = frame.materials[item.material];
	const TextureEntry* albedo = source.albedo != 0 ? textures_.Find(source.albedo) : nullptr;
	const Material& m = source.fields;
	return {
		.texture = albedo != nullptr ? albedo->handle : -1,
		.tint = m.color,
		.wireframe = m.wireframe,
		.cast_shadow = m.cast_shadow,
		.unlit = m.unlit,
		.alpha_cutoff = m.alpha_cutoff,
		.double_sided = m.double_sided,
		.depth_write = (item.flags & draw_flags::kTranslucent) == 0U,
	};
}

void RaylibRenderer::ApplyLighting(const RenderFrame& frame, const View& view) {
	profiling::Zone _zone{"Renderer::Lighting"};
	LightClusters& clusters = gpu_->clusters;
	{
		const auto start = std::chrono::steady_clock::now();
		BuildLightClusters(frame.lights, MakeClusterView(view), clusters);
		stats_.light_cluster_ms = MillisecondsSince(start);
	}
	stats_.lights = static_cast<int>(std::ranges::count(frame.lights, LightKind::Point, &RenderLight::kind));
	stats_.lights_visible = static_cast<int>(clusters.lights.size());
	stats_.lights_dropped = clusters.dropped;
	stats_.lights_cluster_dropped = clusters.cluster_dropped;

	// Each budget warns once when exceeded, and again only after the Frame has held few enough lights to fit it.
	if (stats_.lights <= kMaxVisibleLights) warnedVisible_ = false;
	if (stats_.lights <= kMaxLightsPerCluster) warnedCluster_ = false;
	if (clusters.dropped > 0 && !warnedVisible_) {
		warnedVisible_ = true;
		spdlog::warn(
			"[render] {} point lights in view; only the {} most important are used",
			stats_.lights_visible + clusters.dropped,
			kMaxVisibleLights
		);
	}
	if (clusters.cluster_dropped > 0 && !warnedCluster_) {
		warnedCluster_ = true;
		spdlog::warn(
			"[render] More than {} point lights reach one part of the view; only the most important are used there",
			kMaxLightsPerCluster
		);
	}

	gpu_->UploadLighting(MainDirectionalLight(frame.lights), frame.environment);
}

void RaylibRenderer::DrawDirect(const RenderFrame& frame, const uint32_t index) {
	RaylibGpu& gpu = *gpu_;
	if (!gpu.LitReady()) return;
	const DrawItem& item = frame.draws[index];
	const DrawMaterial material = MaterialOf(frame, item);
	const DepthWriteScope depth{material};

	const auto draw_unit = [&](const UnitMesh mesh, const glm::mat4& model) { gpu.DrawUnit(mesh, model, material); };
	if (ForEachShapePart(item, draw_unit)) return;

	const MeshEntry* mesh = meshes_.Find(item.mesh);
	if (mesh == nullptr) return;
	if (const Mesh* runtime = gpu.LoadedRuntimeMesh(mesh->runtime)) {
		gpu.DrawRuntimeMesh(*runtime, item.transform, material);
		return;
	}
	const auto part = static_cast<int>(item.part);
	if (!gpu.HasModelPart(mesh->model, part)) return;
	Model& model = *gpu.LoadedModel(mesh->model);

	bool skinned = false;
	if (item.extra != kNoExtra && item.extra < frame.skins.size()) {
		const SkinPose& pose = frame.skins[item.extra];
		const int* set = animationSets_.Find(pose.animation_set);
		const SkeletalSet* clips = set != nullptr ? gpu.LoadedAnimationSet(*set) : nullptr;
		if (clips == nullptr || pose.clip < 0 || pose.clip >= clips->count) return;
		if (!gpu.SkinnedReady() || model.boneCount > kMaxSkinningBones) {
			if (reportedSkins_.insert(item.mesh).second) {
				spdlog::error(
					"[RaylibRenderer] A model has {} joints (limit {}) or there is no skinned shader; drawing in bind "
					"pose",
					model.boneCount,
					kMaxSkinningBones
				);
			}
		}
		else {
			// The bones belong to the shared model, so they are set for each skinned entity's parts in turn.
			if (posedModel_ != mesh->model || posedSkin_ != item.extra) {
				const ModelAnimation& clip = clips->clips[pose.clip];
				// floor(time * 1000 / 17) mod frameCount, kept non-negative for any time (raylib's 17 ms frame step).
				const int frame_count = std::max(clip.frameCount, 1);
				const int at = ((static_cast<int>(std::floor(pose.time * 1000.0F / 17.0F)) % frame_count) + frame_count)
							   % frame_count;
				UpdateModelAnimationBones(model, clip, at);
				posedModel_ = mesh->model;
				posedSkin_ = item.extra;
			}
			// A mesh with no bones (a static node in the same file) draws through the ordinary lit program.
			skinned = model.meshes[part].boneMatrices != nullptr;
		}
	}
	gpu.DrawModelPart(mesh->model, part, item.transform, material, skinned);
}

void RaylibRenderer::DrawBatch(const RenderFrame& frame) {
	profiling::Zone _zone{"Renderer::Batch"};
	RaylibGpu& gpu = *gpu_;
	commands_.clear();
	for (const uint32_t index : passes_.batched) {
		const DrawItem& item = frame.draws[index];
		const DrawMaterial material = MaterialOf(frame, item);
		const size_t before = commands_.size();
		const auto queue_unit = [&](const UnitMesh mesh, const glm::mat4& model) {
			commands_.push_back({.mesh = mesh, .transform = model, .material = material});
		};
		if (!ForEachShapePart(item, queue_unit)) {
			const MeshEntry* mesh = meshes_.Find(item.mesh);
			if (mesh == nullptr || mesh->model < 0) continue;
			commands_.push_back({
				.model = mesh->model,
				.part = static_cast<int>(item.part),
				.transform = item.transform,
				.material = material,
			});
		}
		BatchedCount(stats_, item.shape) += static_cast<int>(commands_.size() - before);
	}
	stats_.batched = static_cast<int>(commands_.size());
	if (commands_.empty()) return;

	const auto t0 = std::chrono::steady_clock::now();
	const std::vector<RenderBatchGroup> groups = GroupRenderCommands(commands_, order_);
	stats_.group_ms = MillisecondsSince(t0);
	const auto t1 = std::chrono::steady_clock::now();

	for (const RenderBatchGroup& group : groups) {
		const RenderCommand& head = commands_[order_[group.begin]];
		const bool model = head.model >= 0;
		stats_.instances += static_cast<int>(group.count);
		if (model && !gpu.HasModelPart(head.model, head.part)) continue; // unloaded, or a part the file doesn't hold

		// Instancing draws filled faces; a wireframe group draws item by item, which sets the raster mode per mesh.
		if (gpu.InstancedReady() && IsInstanceable(head.material)) {
			transforms_.clear();
			tints_.clear();
			for (uint32_t k = 0; k < group.count; ++k) {
				const RenderCommand& cmd = commands_[order_[group.begin + k]];
				transforms_.push_back(cmd.transform);
				tints_.push_back(cmd.material.tint);
			}
			const int draws =
				model ? gpu.DrawModelPartInstances(head.model, head.part, head.material, transforms_, tints_)
					  : gpu.DrawUnitInstances(static_cast<UnitMesh>(head.mesh), head.material, transforms_, tints_);
			if (draws >= 0) {
				stats_.draw_calls += draws;
				continue;
			}
		}
		for (uint32_t k = 0; k < group.count; ++k) {
			const RenderCommand& cmd = commands_[order_[group.begin + k]];
			if (model) {
				gpu.DrawModelPart(cmd.model, cmd.part, cmd.transform, cmd.material, false);
			}
			else {
				gpu.DrawUnit(static_cast<UnitMesh>(cmd.mesh), cmd.transform, cmd.material);
			}
		}
		stats_.draw_calls += static_cast<int>(group.count);
	}
	stats_.draw_ms = MillisecondsSince(t1);
}

void RaylibRenderer::Draw3D(const RenderFrame& frame, const View& view) {
	profiling::Zone _zone{"Renderer::3D"};
	// What raylib's BeginMode3D does, from the view's own matrices.
	rlDrawRenderBatchActive();
	rlMatrixMode(RL_PROJECTION);
	rlPushMatrix();
	rlLoadIdentity();
	rlMultMatrixf(glm::value_ptr(DrawProjection(view)));
	rlMatrixMode(RL_MODELVIEW);
	rlLoadIdentity();
	rlMultMatrixf(glm::value_ptr(view.view));
	rlEnableDepthTest();

	const ViewEye eye = EyeOf(view);
	gpu_->UploadCamera(eye.position, eye.forward);
	ApplyLighting(frame, view);

	Frustum frustum;
	frustum.FromViewProj(view.proj * view.view);
	SplitDrawPasses(frame, frustum, eye.position, passes_);
	stats_.culled = passes_.culled;

	posedModel_ = -1;
	posedSkin_ = kNoExtra;
	for (const uint32_t index : passes_.direct) {
		DrawDirect(frame, index);
	}
	// Lines join rlgl's batch, flushed with depth test and depth write on, so a line is hidden wherever drawn geometry
	// is nearer, and a translucent surface in front blends over it.
	for (const Line3D& line : frame.lines) {
		::DrawLine3D(ToRay(line.from), ToRay(line.to), ToRay(line.color));
	}
	DrawBatch(frame);
	// Translucent items last, farthest first, testing depth without writing it.
	for (const uint32_t index : passes_.translucent) {
		DrawDirect(frame, index);
	}
	::EndMode3D();
}

void RaylibRenderer::DrawCanvas(const RenderFrame& frame) const {
	profiling::Zone _zone{"Renderer::Canvas"};
	gpu_->DrawCanvas(frame.canvas, fonts_, [this](const flecs::entity_t texture) {
		const TextureEntry* entry = textures_.Find(texture);
		return entry != nullptr ? entry->handle : -1;
	});
}

void RaylibRenderer::Render(const RenderFrame& frame) {
	profiling::Zone _zone{"Renderer::Render"};
	stats_ = {};
	SyncAssets(frame);

	BeginTextureMode(platform::RaylibCanvas());
	ClearBackground(ToRay(frame.settings.clear_color));
	if (!frame.views.empty()) {
		Draw3D(frame, frame.views.front());
	}
	DrawCanvas(frame);
#ifdef ENGINE_DEBUG_UI
	platform::rlimgui::RenderDrawData(frame.debug_ui);
#endif
	EndTextureMode();
}

} // namespace engine::render
