#include "render_module.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <mutex>
#include <optional>
#include <vector>

#include <spdlog/spdlog.h>

#include <flecs.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <nlohmann/json.hpp>

#include "camera_follow.hpp"
#include "camera_projection.hpp"
#include "engine/animation/animation.hpp"
#include "engine/assets/assets.hpp"
#include "engine/core/core.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/font/font.hpp"
#include "engine/level/level.hpp"
#include "engine/platform/light_clusters.hpp"
#include "engine/platform/platform.hpp"
#include "engine/profiling/profiling.hpp"
#include "engine/scene/scene.hpp"
#include "engine/scripting/scripting.hpp"
#include "engine/spatial/spatial.hpp"
#include "point_light_range.hpp"
#include "render_components.hpp"
#include "render_queue.hpp"
#include "translucent_pass.hpp"

namespace engine::render {

namespace {
using json = nlohmann::json;

// Tracks whether BeginMode3D was actually issued this frame so the primitive systems only draw
// while a 3D pass is open and EndMode3D is balanced against BeginMode3D even when no camera
// exists.
struct Render3DState {
	bool active{false};
	glm::vec3 eye{0.0F}; // the active camera's world position, which the translucent pass sorts by
};

// Timestamp captured when the 3D pass opens, used to measure how long the primitive enqueue systems
// take (from pass open until the flush). Single world / single-threaded pipeline, so a file static
// is sufficient for this diagnostic.
std::chrono::steady_clock::time_point g_render_begin_time;

// Guards RenderQueue::commands during multi-threaded primitive enqueue. Each system run accumulates
// into a local vector (zero contention) and merges here once per invocation.
std::mutex g_render_queue_mutex;

// Thread-counting for the primitive enqueue systems. Uses the same generation-stamp idiom as the
// pathfinding module: Render3DBegin bumps g_render_frame_gen; each enqueuer run callback registers
// itself once per generation via thread_local storage. Plotted as render.enqueue_threads.
std::atomic<int64_t> g_render_threads_active{0};
std::atomic<int64_t> g_render_frame_gen{0};
thread_local int64_t tl_render_frame_gen = -1;

// The platform texture SyncTextureCache uploaded for image Asset `texture`, or -1 when it has none (no Asset, not
// synced yet, or a file that failed to load).
int TextureHandleOf(const TextureCache& cache, const flecs::entity_t texture) {
	if (texture == 0) return -1;
	const auto it = cache.entries.find(texture);
	return it == cache.entries.end() ? -1 : it->second.handle;
}

// Builds a DrawMaterial from a material entity already resolved via e.target<RenderWith>().
// The Albedo and UseShader pairs are on the material entity itself (materials own their
// texture/shader references, consistent with how AAA engines structure material assets). Either pair may be
// inherited from a prefab the material is an instance of.
platform::DrawMaterial MakeDrawMaterial(const flecs::entity mat_e) {
	// Guard an invalid (0) material entity — e.g. a RenderWith target that is unset or not yet
	// resolved. is_valid() is safe for id 0, whereas try_get/ecs_get_id on 0 asserts (debug) or reads
	// out of bounds (release) under flecs 4.x. A material-less primitive renders with the default.
	if (!mat_e.is_valid()) return {};
	const auto* mat = mat_e.try_get<Material>();
	if (!mat) return {};
	const flecs::entity albedo = mat_e.target<Albedo>();
	const flecs::entity shader = mat_e.target<UseShader>();
	return {
		.texture = albedo ? TextureHandleOf(mat_e.world().get<TextureCache>(), albedo) : -1,
		.shader = shader ? mat_e.world().get<ShaderCache>().HandleOf(shader) : -1,
		.tint = mat->color,
		.wireframe = mat->wireframe,
		.cast_shadow = mat->cast_shadow,
		.unlit = mat->unlit,
		.double_sided = mat->double_sided,
	};
}

} // namespace

flecs::entity MaterialSourceOf(const flecs::entity e) {
	if (e.has<Material>()) return e;
	const flecs::entity mat = e.target<RenderWith>();
	if (mat.is_valid()) return mat;
	// Overflow chunk entities are children of a carrier that owns the RenderWith relationship.
	const flecs::entity parent = e.parent();
	return parent.is_valid() ? parent.target<RenderWith>() : flecs::entity{};
}

namespace {

// Resolves an entity's draw material. Inline components on the entity itself take precedence over a
// RenderWith material entity. The inline path is important for performance: high-count entities
// (e.g. thousands of agents) that each need a distinct colour should carry a plain Material value
// rather than a unique RenderWith target — a unique relationship pair per entity would put every
// entity in its own Flecs table (archetype fragmentation) and destroy iteration performance.
// Falls back to the parent entity's RenderWith for overflow chunk children that inherit material.
platform::DrawMaterial ResolveDrawMaterial(const flecs::entity e) { return MakeDrawMaterial(MaterialSourceOf(e)); }

// Entities must have a material source to draw: inline Material, a direct (RenderWith,*) pair, or a parent with
// (RenderWith,*) — the latter covers overflow chunk children whose atlas/material is inherited from the carrier entity.
bool HasMaterialSource(const flecs::entity entity) {
	if (entity.has<Material>() || entity.has<RenderWith>(flecs::Wildcard)) return true;
	const flecs::entity parent = entity.parent();
	return parent.is_valid() && parent.has<RenderWith>(flecs::Wildcard);
}

// The shared gate of the direct per-entity draw systems: nothing when 3D rendering is inactive, the entity has
// no material source, or the opt-in frustum cull rejects it; otherwise the entity's draw material.
std::optional<platform::DrawMaterial> ResolveDrawable(const flecs::entity entity, const spatial::WorldTransform& wt) {
	const flecs::world world = entity.world();
	if (!world.get<Render3DState>().active) return std::nullopt;
	if (!HasMaterialSource(entity)) return std::nullopt;
	// Opt-in sphere frustum cull: only applied to entities that carry FrustumCullRadius
	// (e.g. per-entity creature/NPC sprites). Dynamic, skinned and translucent draws without
	// the component are never position-culled.
	if (const auto* fcr = entity.try_get<FrustumCullRadius>()) {
		const auto& cull = world.get<CameraFrustum>();
		if (cull.valid && !cull.frustum.ContainsSphere(glm::vec3(wt.matrix[3]), fcr->radius)) return std::nullopt;
	}
	return ResolveDrawMaterial(entity);
}

// The skinned-model pose an entity's AnimationPlayer selects: clip 0 at time 0 without a player, and the first clip
// for an unbound player (clip_index -1).
platform::SkeletalPose PoseOf(const flecs::entity entity) {
	if (const auto* player = entity.try_get<animation::AnimationPlayer>(); player != nullptr) {
		return {.clip = std::max(player->clip_index, 0), .time = player->time};
	}
	return {};
}

// The translucent pass's draw for a Translucent entity, or nothing when it has no drawable shape, its model or mesh
// isn't loaded yet, or ResolveDrawable rejects it. The material keeps depth testing but drops depth writes, so a
// translucent object never hides what draws after it.
std::optional<TranslucentDraw> CollectTranslucentDraw(const flecs::entity e, const spatial::WorldTransform& wt) {
	auto material = ResolveDrawable(e, wt);
	if (!material) return std::nullopt;
	material->depth_write = false;
	TranslucentDraw draw{.center = glm::vec3(wt.matrix[3]), .transform = wt.matrix, .material = *material};

	if (const auto* cube = e.try_get<CubePrimitive>()) {
		draw.shape = TranslucentShape::Cube;
		draw.size = cube->size;
		return draw;
	}
	if (const auto* sphere = e.try_get<SpherePrimitive>()) {
		draw.shape = TranslucentShape::Sphere;
		draw.size = glm::vec3(sphere->radius);
		return draw;
	}
	if (const auto* quad = e.try_get<QuadPrimitive>()) {
		draw.shape = TranslucentShape::Quad;
		draw.size = {quad->size.x, quad->size.y, 0.0F};
		return draw;
	}
	if (const auto* capsule = e.try_get<CapsulePrimitive>()) {
		draw.shape = TranslucentShape::Capsule;
		draw.size = {capsule->radius, capsule->height, 0.0F};
		return draw;
	}
	if (const flecs::entity mesh = e.target<UseMesh>()) {
		const flecs::world world = e.world();
		if (const int dynamic = world.get<DynamicMeshCache>().HandleOf(mesh); dynamic >= 0) {
			draw.shape = TranslucentShape::DynamicMesh;
			draw.handle = dynamic;
			return draw;
		}
		draw.handle = world.get<MeshCache>().HandleOf(mesh);
		if (draw.handle < 0) return std::nullopt;
		const flecs::entity set = e.target<animation::UseAnimationSet>();
		if (!set) {
			draw.shape = TranslucentShape::Mesh;
			return draw;
		}
		draw.skeletal_set = world.get<AnimationSetCache>().HandleOf(set);
		if (draw.skeletal_set < 0) return std::nullopt;
		draw.shape = TranslucentShape::SkinnedMesh;
		draw.pose = PoseOf(e);
		return draw;
	}
	return std::nullopt;
}

// Issues one translucent draw through the same platform call its opaque counterpart uses.
void DrawTranslucent(platform::Platform& p, const TranslucentDraw& d) {
	switch (d.shape) {
	case TranslucentShape::Cube: p.DrawCube(d.transform, d.size, d.material); break;
	case TranslucentShape::Sphere: p.DrawSphere(d.transform, d.size.x, d.material); break;
	case TranslucentShape::Quad: p.DrawQuad(d.transform, {d.size.x, d.size.y}, d.material); break;
	case TranslucentShape::Capsule: p.DrawCapsule(d.transform, d.size.x, d.size.y, d.material); break;
	case TranslucentShape::Mesh: p.DrawMesh(d.handle, d.transform, d.material); break;
	case TranslucentShape::SkinnedMesh:
		p.DrawSkinnedMesh(d.handle, d.skeletal_set, d.pose, d.transform, d.material);
		break;
	case TranslucentShape::DynamicMesh: p.DrawDynamicMesh(d.handle, d.transform, d.material); break;
	}
}

// Largest per-axis world scale encoded in a model matrix (length of its longest basis column). Used
// to grow a primitive's unit bounding radius into world space for frustum culling.
float MaxAxisScale(const glm::mat4& m) {
	const float sx = glm::length(glm::vec3(m[0]));
	const float sy = glm::length(glm::vec3(m[1]));
	const float sz = glm::length(glm::vec3(m[2]));
	return glm::max(sx, glm::max(sy, sz));
}

// Frustum-culls a primitive (unit-mesh bounding radius `unit_radius`) and, if visible, appends a
// draw command to the shared render queue. Used by the capsule system (three sub-meshes per entity,
// non-threaded). The high-throughput instanced-primitive enqueuer inlines this logic directly so
// it can use a precomputed mesh handle and avoid the per-entity PrimitiveMesh() lookup.
void EnqueuePrimitive(
	platform::Platform& p,
	const platform::PrimitiveShape shape,
	const float unit_radius,
	const glm::mat4& model,
	const platform::DrawMaterial& material,
	RenderQueue& queue,
	RenderStats& stats,
	const CameraFrustum& cull
) {
	if (cull.valid) {
		const float radius = unit_radius * MaxAxisScale(model) * 1.1f; // small margin avoids popping
		if (!cull.frustum.ContainsSphere(glm::vec3(model[3]), radius)) {
			++stats.culled;
			return;
		}
	}
	queue.commands.push_back({.mesh = p.PrimitiveMesh(shape), .transform = model, .material = material});
	++stats.queued;
}

// The system `name`, in PreStore, that keeps `Cache` in step with the path Assets holding `Data` (ADR 0012): an Asset
// it hasn't seen gets `load(platform, asset)`'s handle, and the handle of an Asset gone since the last pass goes to
// `unload`. Runtime Assets, which have no file to load, are SyncDynamicMeshCache's. Not Pausable and not
// scene-scoped: anything drawn in any scene may need it.
template<typename Cache, typename Data, typename Load, typename Unload>
void RegisterAssetCacheSync(const flecs::world& world, const char* name, Load load, Unload unload) {
	world.system<const Data>(name)
		.template with<const assets::AssetPath>()
		.kind(flecs::PreStore)
		.run([load, unload](flecs::iter& it) {
			auto& cache = it.world().template get_mut<Cache>();
			auto& platform = *it.world().template get<platform::PlatformRef>().ptr;
			const uint64_t pass = ++cache.pass;
			while (it.next()) {
				for (const auto i : it) {
					auto [entry, added] = cache.entries.try_emplace(it.entity(i).id());
					entry->second.seen = pass;
					if (added) {
						entry->second.handle = load(platform, it.entity(i));
					}
				}
			}
			std::erase_if(cache.entries, [&platform, &unload, pass](const auto& entry) {
				if (entry.second.seen == pass) return false;
				if (entry.second.handle >= 0) {
					unload(platform, entry.second.handle);
				}
				return true;
			});
		});
}

// True when the frustum rejects a loaded model. An entity's own FrustumCullRadius replaces the model's bounds; a model
// with neither is never culled.
bool IsModelCulled(
	const platform::Platform& p,
	const CameraFrustum& cull,
	const int model,
	const glm::mat4& transform,
	const FrustumCullRadius* own_radius
) {
	if (!cull.valid) return false;
	if (own_radius != nullptr) return !cull.frustum.ContainsSphere(glm::vec3(transform[3]), own_radius->radius);
	const std::optional<platform::BoundingSphere> bounds = p.MeshBounds(model);
	if (!bounds) return false;
	const auto center = glm::vec3(transform * glm::vec4(bounds->center, 1.0F));
	const float radius = bounds->radius * MaxAxisScale(transform) * 1.1F; // same margin as the primitives
	return !cull.frustum.ContainsSphere(center, radius);
}

// Builds a DrawMaterial from inline component columns (fast path). A null `mat` yields defaults.
platform::DrawMaterial MaterialFromColumns(const Material* mat, const int texture, const int shader) {
	if (mat == nullptr) return {};
	return {
		.texture = texture,
		.shader = shader,
		.tint = mat->color,
		.wireframe = mat->wireframe,
		.cast_shadow = mat->cast_shadow,
		.unlit = mat->unlit,
		.double_sided = mat->double_sided,
	};
}

// Registers an OnStore system that enqueues primitive TPrim into the render queue (culled), mapping
// its component to a built-in mesh + model matrix via `to_model`. Batched/instanced at flush time.
// Translucent entities are skipped: the batch reorders by state, so they draw in the sorted pass.
//
// Performance: this is the hot path for scenes with tens of thousands of primitives, so it is
// written the idiomatic ECS way. It uses .run to fetch the per-frame singletons (Render3DState,
// RenderQueue, RenderStats, CameraFrustum, PlatformRef) ONCE per invocation rather than once per
// entity, and reads Material as a self column and the Albedo and UseShader pairs per table (direct field access) instead of
// per-entity try_get lookups. Entities that instead use a RenderWith material entity (rare, low
// count) fall back to a per-entity relationship lookup.
//
// `zone_name` is a compile-time string used for the Tracy zone so each primitive type appears as a
// distinct named span in the timeline. `type_counter` is a pointer-to-member of RenderStats for the
// per-type queued count (e.g. &RenderStats::queued_quads) accumulated under the queue lock.
template<typename TPrim, typename ToModel>
void RegisterPrimitiveEnqueuer(
	const flecs::world& world,
	const char* name,
	const char* zone_name,
	const platform::PrimitiveShape shape,
	const float unit_radius,
	ToModel to_model,
	int RenderStats::* type_counter = nullptr
) {
	world.system<const spatial::WorldTransform, const TPrim>(name)
		.kind(flecs::OnStore)
		.template with<const Material>()
		.self()
		.optional() // field 2
		.template with<Albedo>(flecs::Wildcard)
		.optional() // field 3: self or inherited through IsA, one target per table
		.template with<UseShader>(flecs::Wildcard)
		.optional()                      // field 4: self or inherited through IsA, one target per table
		.template without<Translucent>() // drawn by the translucent pass instead
		.multi_threaded(true)
		.run([shape, unit_radius, to_model, zone_name, type_counter](flecs::iter& it) {
			profiling::Zone _zone{zone_name}; // per-primitive dynamic zone name
			const auto world = it.world();
			if (!world.get<Render3DState>().active) {
				it.fini(); // a run callback that returns before it.next() owns finishing the iterator
				return;
			}

			// Count distinct worker threads executing primitive enqueue this frame, using the
			// same generation-stamp pattern as the pathfinding thread counter.
			const int64_t cur_gen = g_render_frame_gen.load(std::memory_order_relaxed);
			if (tl_render_frame_gen != cur_gen) {
				tl_render_frame_gen = cur_gen;
				g_render_threads_active.fetch_add(1, std::memory_order_relaxed);
			}

			const auto& cull = world.get<CameraFrustum>();
			const auto& textures = world.get<TextureCache>();
			const auto& shaders = world.get<ShaderCache>();
			auto* platform = world.get<platform::PlatformRef>().ptr;

			// Accumulate into a thread-local buffer so concurrent system invocations never race on
			// the shared RenderQueue. One bulk-insert under a lock merges them after all entities
			// are processed, minimising lock contention to a single acquisition per system run.
			std::vector<platform::RenderCommand> local_cmds;
			int local_queued = 0;
			int local_culled = 0;

			// PrimitiveMesh maps a PrimitiveShape enum to a stable GPU mesh handle. `shape` is a
			// compile-time constant captured by the lambda, so this is the same handle every frame.
			// Call it once here rather than inside the per-entity push_back.
			const int mesh_handle = platform->PrimitiveMesh(shape);

			while (it.next()) {
				const auto wt = it.field<const spatial::WorldTransform>(0);
				const auto prim = it.field<const TPrim>(1);
				const bool has_inline = it.is_set(2);
				const bool has_albedo = it.is_set(3);
				const bool has_shader = it.is_set(4);

				// Resolve the optional column pointers once per table rather than once per entity.
				// it.field<T>(N) is a stable pointer into iter->ptrs[] for the whole table; calling
				// it inside the for loop (as it.field<T>(N)[i]) redundantly resolves it each time.
				const Material* mat_ptr = has_inline ? &it.field<const Material>(2)[0] : nullptr;
				const int albedo = has_albedo ? TextureHandleOf(textures, it.pair(3).second()) : -1;
				const int shader = has_shader ? shaders.HandleOf(it.pair(4).second()) : -1;

				for (const auto i : it) {
					// Compute the world-space model matrix first — the frustum check needs the
					// world center (model[3]) and scale (MaxAxisScale). Skip material resolution
					// for culled entities: avoids the column index or RenderWith lookup entirely.
					const glm::mat4 model = to_model(wt[i].matrix, prim[i]);
					if (cull.valid) {
						const float radius = unit_radius * MaxAxisScale(model) * 1.1f;
						if (!cull.frustum.ContainsSphere(glm::vec3(model[3]), radius)) {
							++local_culled;
							continue;
						}
					}

					platform::DrawMaterial material;
					if (has_inline) {
						material = MaterialFromColumns(mat_ptr + i, albedo, shader);
					}
					else {
						material = MakeDrawMaterial(it.entity(i).target<RenderWith>());
					}
					local_cmds.push_back({.mesh = mesh_handle, .transform = model, .material = material});
					++local_queued;
				}
			}

			// Acquire the lock first so the get_mut dirty-mark and the vector mutations are
			// all serialised — calling get_mut from multiple worker threads before the lock
			// is a data race on Flecs' table-dirty tracking metadata.
			std::lock_guard lock(g_render_queue_mutex);
			auto& queue = world.get_mut<RenderQueue>();
			auto& stats = world.get_mut<RenderStats>();
			queue.commands.insert(
				queue.commands.end(),
				std::make_move_iterator(local_cmds.begin()),
				std::make_move_iterator(local_cmds.end())
			);
			stats.queued += local_queued;
			stats.culled += local_culled;
			if (type_counter != nullptr) {
				stats.*type_counter += local_queued;
			}
		})
		.template add<scene::GameScene>();
}

// Logs each light budget the first time a frame exceeds it (see PointLightOverflowLog).
void LogLightOverflow(const flecs::world& world, const platform::LightingStats& lighting, const int scene_lights) {
	auto& log = world.get_mut<PointLightOverflowLog>();
	if (scene_lights <= platform::kMaxVisibleLights) log.warned_visible = false;
	if (scene_lights <= platform::kMaxLightsPerCluster) log.warned_cluster = false;
	if (lighting.dropped > 0 && !log.warned_visible) {
		log.warned_visible = true;
		ecs::Log(world).warn(
			"[render] {} point lights in view; only the {} most important are used",
			lighting.visible + lighting.dropped,
			platform::kMaxVisibleLights
		);
	}
	if (lighting.cluster_dropped > 0 && !log.warned_cluster) {
		log.warned_cluster = true;
		ecs::Log(world).warn(
			"[render] More than {} point lights reach one part of the view; only the most important are used there",
			platform::kMaxLightsPerCluster
		);
	}
}

// Reads a camera's `projection` from its reflected Projection constants, matching the lowercase spelling scenes use
// ("orthographic"). An unknown value warns with the accepted names and falls back to Perspective.
Projection ParseProjection(const flecs::entity e, const std::string& name) {
	const flecs::world world = e.world();
	std::string accepted;
	for (int value = 0;; ++value) {
		const flecs::entity constant = world.to_entity(static_cast<Projection>(value));
		if (!constant.is_valid()) break;
		std::string constant_name = constant.name().c_str();
		std::ranges::transform(constant_name, constant_name.begin(), [](const unsigned char c) {
			return static_cast<char>(std::tolower(c));
		});
		if (constant_name == name) return static_cast<Projection>(value);
		accepted += (accepted.empty() ? "'" : ", '") + constant_name + "'";
	}
	ecs::Log(world).warn(
		"[Render] Unknown camera projection '{}' on entity '{}' (accepted: {}); using 'perspective'",
		name,
		e.name().c_str() != nullptr ? e.name().c_str() : "",
		accepted
	);
	return Projection::Perspective;
}

void RegisterRenderLevelLoaders(const flecs::world& world) {
	using core::JRgba;
	using core::JVec2;
	using core::JVec3;

	level::RegisterComponentLoader(world, "camera", [](const flecs::entity e, const json& j) {
		Camera c{};
		c.up = JVec3(j, "up", c.up);
		c.fov = j.value("fov", c.fov);
		c.aspect_ratio = j.value("aspect_ratio", c.aspect_ratio);
		c.near_plane = j.value("near", c.near_plane);
		c.far_plane = j.value("far", c.far_plane);
		c.projection = ParseProjection(e, j.value("projection", std::string{"perspective"}));
		c.ortho_size = j.value("ortho_size", c.ortho_size);
		e.set<Camera>(c);
	});
	// camera_follow: offset, smoothing and an optional bounds box ({"min": [..], "max": [..]}). The followed entity
	// comes from the "follow_target" ref below.
	level::RegisterComponentLoader(world, "camera_follow", [](const flecs::entity e, const json& j) {
		CameraFollow f{};
		f.offset = JVec3(j, "offset", f.offset);
		f.smoothing = j.value("smoothing", f.smoothing);
		if (j.contains("bounds")) {
			const json& b = j["bounds"];
			f.use_bounds = true;
			f.bounds_min = JVec3(b, "min", f.bounds_min);
			f.bounds_max = JVec3(b, "max", f.bounds_max);
		}
		e.set<CameraFollow>(f);
	});
	level::RegisterComponentLoader(world, "cube", [](const flecs::entity e, const json& j) {
		e.set<CubePrimitive>({JVec3(j, "size", glm::vec3{1.0F})});
	});
	level::RegisterComponentLoader(world, "sphere", [](const flecs::entity e, const json& j) {
		e.set<SpherePrimitive>({j.value("radius", 0.5F)});
	});
	level::RegisterComponentLoader(world, "quad", [](const flecs::entity e, const json& j) {
		e.set<QuadPrimitive>({JVec2(j, "size", glm::vec2{1.0F})});
	});
	level::RegisterComponentLoader(world, "capsule", [](const flecs::entity e, const json& j) {
		e.set<CapsulePrimitive>({.radius = j.value("radius", 0.5F), .height = j.value("height", 1.0F)});
	});
	level::RegisterComponentLoader(world, "mesh", [](const flecs::entity e, const json& j) {
		const std::string path = assets::ResolveAsset(e.world(), j.value("path", std::string{}));
		assets::Use<UseMesh>(e, assets::LoadMesh(e.world(), path));
	});
	level::RegisterTag<Translucent>(world, "translucent");
	level::RegisterComponentLoader(world, "material", [](const flecs::entity e, const json& j) {
		Material m{};
		m.color = JRgba(j, "color", m.color);
		m.wireframe = j.value("wireframe", m.wireframe);
		m.cast_shadow = j.value("cast_shadow", m.cast_shadow);
		m.unlit = j.value("unlit", m.unlit);
		m.double_sided = j.value("double_sided", m.double_sided);
		e.set<Material>(m);
	});
	level::RegisterComponentLoader(world, "albedo", [](const flecs::entity e, const json& j) {
		assets::UseTexture<Albedo>(e, assets::ResolveAsset(e.world(), j.value("path", std::string{})));
	});
	level::RegisterComponentLoader(world, "shader", [](const flecs::entity e, const json& j) {
		std::vector<platform::ShaderStage> stages;
		if (j.contains("stages")) {
			for (const auto& s : j.at("stages")) {
				stages.push_back({.type = s.value("type", std::string{}), .path = s.value("path", std::string{})});
			}
		}
		assets::Use<UseShader>(e, assets::LoadShader(e.world(), stages));
	});
	level::RegisterComponentLoader(world, "directional_light", [](const flecs::entity e, const json& j) {
		DirectionalLight dl{};
		dl.direction = JVec3(j, "direction", dl.direction);
		dl.color = JRgba(j, "color", dl.color);
		dl.intensity = j.value("intensity", dl.intensity);
		dl.specular_strength = j.value("specular_strength", dl.specular_strength);
		dl.shininess = j.value("shininess", dl.shininess);
		dl.casts_shadows = j.value("casts_shadows", dl.casts_shadows);
		dl.shadow_ground_y = j.value("shadow_ground_y", dl.shadow_ground_y);
		dl.shadow_color = JRgba(j, "shadow_color", dl.shadow_color);
		e.set<DirectionalLight>(dl);
	});

	level::RegisterComponentLoader(world, "point_light", [](const flecs::entity e, const json& j) {
		PointLight pl{};
		pl.color = JRgba(j, "color", pl.color);
		pl.intensity = j.value("intensity", pl.intensity);
		pl.constant = j.value("constant", pl.constant);
		pl.linear = j.value("linear", pl.linear);
		pl.quadratic = j.value("quadratic", pl.quadratic);
		pl.range = j.value("range", pl.range);
		e.set<PointLight>(pl);
	});

	level::RegisterSingletonLoader(world, "ambient_light", [](const flecs::world& w, const json& j) {
		AmbientLight al{};
		al.color = JRgba(j, "color", al.color);
		al.intensity = j.value("intensity", al.intensity);
		w.set<AmbientLight>(al);
	});

	// render_with: the parent renderable uses the freshly built (nested) child as its material entity.
	level::RegisterLink(world, "render_with", [](const flecs::entity parent, const flecs::entity child) {
		parent.add<RenderWith>(child);
	});

	// look_at: aim a camera at another named entity — the 3D pass reads that entity's WorldTransform.
	level::RegisterRef(world, "look_at", [](const flecs::entity self, const flecs::entity target) {
		self.add<LookAt>(target);
	});

	// follow_target: the entity a camera_follow camera tracks (its WorldTransform position plus the offset).
	level::RegisterRef(world, "follow_target", [](const flecs::entity self, const flecs::entity target) {
		self.add<FollowTarget>(target);
	});

	level::RegisterComponentLoader(world, "sprite_atlas", [](const flecs::entity e, const json& j) {
		SpriteAtlas sa{};
		sa.texture_path = assets::ResolveAsset(e.world(), j.value("texture_path", std::string{}));
		sa.image_width_px = j.value("image_width_px", 1U);
		sa.image_height_px = j.value("image_height_px", 1U);
		ecs::Log(e.world())
			.info("[SpriteAtlas] Set up '{}' ({}x{})", sa.texture_path, sa.image_width_px, sa.image_height_px);
		e.set<SpriteAtlas>(sa);
	});

	// "use_sprite_atlas" ref: records the UseSpriteAtlas(consumer → atlas) relationship.
	level::RegisterRef(world, "use_sprite_atlas", [](const flecs::entity self, const flecs::entity target) {
		self.add<UseSpriteAtlas>(target);
		// Wire RenderWith so the render system finds the atlas as the material source.
		// The atlas entity has Material + Albedo set by SpriteAtlasAutoMaterial.
		if (!self.has<RenderWith>(flecs::Wildcard)) self.add<RenderWith>(target);
	});
}
} // namespace

RenderModule::RenderModule(const flecs::world& world) {
	world.component<Render3DState>();
	world.set<Render3DState>({});
	world.component<RenderQueue>();
	world.set<RenderQueue>({});
	world.component<LineQueue>();
	world.set<LineQueue>({});
	world.component<PointLightQueue>();
	world.set<PointLightQueue>({});
	world.component<RenderStats>();
	world.set<RenderStats>({});
	world.component<CameraFrustum>();
	world.set<CameraFrustum>({});
	world.component<TextureCache>();
	world.set<TextureCache>({});
	world.component<MeshCache>();
	world.set<MeshCache>({});
	world.component<DynamicMeshCache>();
	world.set<DynamicMeshCache>({});
	world.component<AnimationSetCache>();
	world.set<AnimationSetCache>({});
	world.component<ShaderCache>();
	world.set<ShaderCache>({});
	world.component<FontCache>();
	world.set<FontCache>({});

	// === Asset Roles ===
	assets::RegisterAssetRole<Albedo>(world);
	assets::RegisterAssetRole<NormalMap>(world);
	assets::RegisterAssetRole<OrmMap>(world);
	assets::RegisterAssetRole<EmissiveMap>(world);
	assets::RegisterAssetRole<UseMesh>(world);
	assets::RegisterAssetRole<UseShader>(world);

	// === Reflection ===
	world.component<RenderWith>().add(flecs::Exclusive);
	world.component<FrustumCullRadius>().member<float>("radius");
	world.component<LookAt>().add(flecs::Exclusive);
	world.component<FollowTarget>().add(flecs::Exclusive);
	world.component<CameraFollow>()
		.member<glm::vec3>("offset")
		.member<float>("smoothing")
		.member<bool>("use_bounds")
		.member<glm::vec3>("bounds_min")
		.member<glm::vec3>("bounds_max");
	world.component<SpriteAtlas>()
		.member<std::string>("texture_path")
		.member<uint32_t>("image_width_px")
		.member<uint32_t>("image_height_px");
	world.component<UseSpriteAtlas>(); // not exclusive — multiple consumers can share one atlas
	world.component<Projection>()
		.constant("Perspective", Projection::Perspective)
		.constant("Orthographic", Projection::Orthographic);
	scripting::RegisterEnumConstantsForScripts<Projection>(
		world,
		"Projection",
		{{"Perspective", Projection::Perspective}, {"Orthographic", Projection::Orthographic}}
	);
	world.component<Camera>()
		.member<glm::vec3>("up")
		.member<float>("fov")
		.member<float>("aspect_ratio")
		.member<float>("near_plane")
		.member<float>("far_plane")
		.member<Projection>("projection")
		.member<float>("ortho_size");
	world.component<CubePrimitive>().member<glm::vec3>("size");
	world.component<SpherePrimitive>().member<float>("radius");
	world.component<QuadPrimitive>().member<glm::vec2>("size");
	world.component<CapsulePrimitive>().member<float>("radius").member<float>("height");
	world.component<AmbientLight>().member<core::Rgba>("color").member<float>("intensity");
	world.component<Translucent>();
	world.component<DirectionalLight>()
		.member<glm::vec3>("direction")
		.member<core::Rgba>("color")
		.member<float>("intensity")
		.member<float>("specular_strength")
		.member<float>("shininess")
		.member<bool>("casts_shadows")
		.member<float>("shadow_ground_y")
		.member<core::Rgba>("shadow_color");
	world.component<PointLightOverflowLog>();
	world.set<PointLightOverflowLog>({});
	world.component<PointLight>()
		.member<core::Rgba>("color")
		.member<float>("intensity")
		.member<float>("constant")
		.member<float>("linear")
		.member<float>("quadratic")
		.member<float>("range");
	world.component<Material>()
		.member<core::Rgba>("color")
		.member<bool>("wireframe")
		.member<bool>("cast_shadow")
		.member<bool>("unlit")
		.member<bool>("double_sided")
		.add<scripting::ScriptTraversal>(world.component<RenderWith>());

	// === Scripting ===
	scripting::RegisterComponentForScripts(world, world.component<Camera>());
	scripting::RegisterComponentForScripts(world, world.component<CameraFollow>());
	scripting::RegisterComponentForScripts(world, world.component<CubePrimitive>());
	scripting::RegisterComponentForScripts(world, world.component<SpherePrimitive>());
	scripting::RegisterComponentForScripts(world, world.component<QuadPrimitive>());
	scripting::RegisterComponentForScripts(world, world.component<CapsulePrimitive>());
	scripting::RegisterComponentForScripts(world, world.component<AmbientLight>());
	scripting::RegisterComponentForScripts(world, world.component<DirectionalLight>());
	scripting::RegisterComponentForScripts(world, world.component<PointLight>());
	scripting::RegisterComponentForScripts(world, world.component<Material>());
	scripting::RegisterComponentForScripts(world, world.component<SpriteAtlas>());

	// === Script globals: string GetAlbedo(Entity) and SetAlbedo(Entity, const string &in path) ===
	// The albedo of the entity's material source (MaterialSourceOf): the texture Asset's path, "" for none. SetAlbedo
	// points it at the texture for `path` (an asset path as the level loader resolves it), or removes it for "".
	const auto entity_type = scripting::ScriptValueType::MakeObject(world.component<scripting::ScriptEntityRef>());
	const auto string_type = scripting::ScriptValueType::MakeString();
	const auto material_of = [](const scripting::ScriptCallContext& ctx) {
		const auto* ref = static_cast<scripting::ScriptEntityRef*>(ctx.GetArgObject(0));
		const flecs::entity e = ref != nullptr ? ref->GetEntity() : flecs::entity{};
		if (!e.is_valid()) return flecs::entity{};
		const flecs::entity source = MaterialSourceOf(e);
		return source.is_valid() ? source : e;
	};
	scripting::RegisterGlobalFunctionForScripts(
		world,
		scripting::ScriptMethodSignature{
			.name = "GetAlbedo",
			.return_type = string_type,
			.params = {{.type = entity_type, .by_reference = false, .name = "entity"}},
		},
		[material_of](scripting::ScriptCallContext& ctx, const flecs::world&) {
			const flecs::entity material = material_of(ctx);
			ctx.SetReturnString(material.is_valid() ? assets::PathOf<Albedo>(material) : std::string{});
		}
	);
	scripting::RegisterGlobalFunctionForScripts(
		world,
		scripting::ScriptMethodSignature{
			.name = "SetAlbedo",
			.return_type = scripting::ScriptValueType::MakeVoid(),
			.params =
				{{.type = entity_type, .by_reference = false, .name = "entity"},
				 {.type = string_type, .by_reference = true, .name = "path"}},
		},
		[material_of](const scripting::ScriptCallContext& ctx, const flecs::world&) {
			const flecs::entity material = material_of(ctx);
			if (material.is_valid()) {
				assets::UseTexture<Albedo>(material, ctx.GetArgString(1));
			}
		}
	);

	// === Script globals: string GetMesh(Entity) and SetMesh(Entity, const string &in path) ===
	scripting::RegisterAssetRoleForScripts<UseMesh>(world, "Mesh", [](const flecs::entity e, const std::string& path) {
		assets::Use<UseMesh>(e, assets::LoadMesh(e.world(), path));
	});

	// === Script global: DrawLine3D(const vec3 &in from, const vec3 &in to, const Rgba &in color) ===
	// Pushes onto the LineQueue, so a script's Tick draws a depth-tested line this frame (see LineQueue).
	const auto vec3_type = scripting::ScriptValueType::MakeObject(world.component<glm::vec3>());
	scripting::RegisterGlobalFunctionForScripts(
		world,
		scripting::ScriptMethodSignature{
			.name = "DrawLine3D",
			.return_type = scripting::ScriptValueType::MakeVoid(),
			.params =
				{{.type = vec3_type, .by_reference = true, .name = "from"},
				 {.type = vec3_type, .by_reference = true, .name = "to"},
				 {.type = scripting::ScriptValueType::MakeObject(world.component<core::Rgba>()),
				  .by_reference = true,
				  .name = "color"}},
		},
		[](const scripting::ScriptCallContext& ctx, const flecs::world& w) {
			w.get_mut<LineQueue>().lines.push_back({
				.from = *static_cast<const glm::vec3*>(ctx.GetArgObject(0)),
				.to = *static_cast<const glm::vec3*>(ctx.GetArgObject(1)),
				.color = *static_cast<const core::Rgba*>(ctx.GetArgObject(2)),
			});
		}
	);

	// === Level loader ===
	RegisterRenderLevelLoaders(world);

	// === OBSERVERS ===
	// OnSet only: an undeferred set fires OnAdd before the value is copied, so texture_path would be empty.
	world.observer<const SpriteAtlas>("SpriteAtlasAutoMaterial")
		.event(flecs::OnSet)
		.each([](const flecs::entity e, const SpriteAtlas& sa) {
			if (e.has<Albedo>(flecs::Wildcard)) return; // already set up
			e.set<Material>({.color = {.r = 255, .g = 255, .b = 255, .a = 255}});
			assets::UseTexture<Albedo>(e, sa.texture_path);
		});

	world.observer<>("LinkSpriteAtlasToRenderWith")
		.event(flecs::OnAdd)
		.with<UseSpriteAtlas>(flecs::Wildcard)
		.each([](const flecs::entity e) {
			if (e.has<RenderWith>(flecs::Wildcard)) return;
			e.add<RenderWith>(e.target<UseSpriteAtlas>());
		});

	// === SYSTEM: Follow camera ===
	// PreStore, registered after spatial's TransformPropagation (SpatialModule imports first, and a phase runs its
	// systems in registration order), so the target's WorldTransform is this frame's. The camera's own WorldTransform
	// is recomposed here because TransformPropagation already ran for it.
	std::ignore = world.system<spatial::Transform, spatial::WorldTransform, const CameraFollow>("CameraFollowUpdate")
					  .kind(flecs::PreStore)
					  .each([](const flecs::iter& it,
							   const size_t i,
							   spatial::Transform& local,
							   spatial::WorldTransform& world_transform,
							   const CameraFollow& follow) {
						  const flecs::entity target = it.entity(i).target<FollowTarget>();
						  if (!target) return;
						  const auto* target_wt = target.try_get<spatial::WorldTransform>();
						  if (target_wt == nullptr) return;
						  local.position = FollowPosition(follow, local.position, target_wt->position, it.delta_time());
						  spatial::ComposeWorldTransform(local, nullptr, world_transform);
					  })
					  .add<scene::GameScene>()
					  .add<ecs::Pausable>();

	// === SYSTEM: Open the 3D pass ===

	// // Camera query: the camera's own WorldTransform (eye, field 0) + Camera (field 1), then the LookAt
	// term (field 2) binding the aim entity into the $target variable, then that target's optional
	// WorldTransform read from $target (field 3). The binding term precedes the read so $target is
	// bound before it is dereferenced; both are optional so a camera without a LookAt still matches
	// (field 3 unset → fall back to the camera's own forward). The aim point is thus derived directly
	// from the target entity's transform; the camera stores no target position.
	const auto camera_query = world.query_builder<const spatial::WorldTransform, const Camera>()
								  .with<LookAt>()
								  .second("$target")
								  .optional()
								  .with<const spatial::WorldTransform>()
								  .src("$target")
								  .optional()
								  .build();

	// The drawing side pulls image Assets (ADR 0012): upload an image not seen before, rewrite one whose version moved,
	// upload afresh one whose size or sampler changed, and free the GPU texture of an Asset that is gone. PreStore, so
	// every OnStore draw finds this Frame's handles. Not Pausable and not scene-scoped: anything drawn in any scene may
	// need a texture.
	world.system<const assets::ImageData>("SyncTextureCache").kind(flecs::PreStore).run([](flecs::iter& it) {
		auto& cache = it.world().get_mut<TextureCache>();
		auto& platform = *it.world().get<platform::PlatformRef>().ptr;
		const uint64_t pass = ++cache.pass;
		while (it.next()) {
			const auto images = it.field<const assets::ImageData>(0);
			for (const auto i : it) {
				const assets::ImageData& image = images[i];
				auto [entry, added] = cache.entries.try_emplace(it.entity(i).id());
				TextureCache::Entry& cached = entry->second;
				cached.seen = pass;
				if (!added && cached.version == image.version && cached.sampler == image.sampler) continue;
				cached.version = image.version;
				if (cached.handle >= 0
					&& cached.width == image.width
					&& cached.height == image.height
					&& cached.sampler == image.sampler) {
					platform.UpdateTexture(cached.handle, image.rgba);
					continue;
				}
				if (cached.handle >= 0) {
					platform.UnloadTexture(cached.handle);
				}
				cached.handle = -1;
				cached.sampler = image.sampler;
				if (image.rgba.empty()) continue; // a file that failed to load: drawn untextured
				cached.width = image.width;
				cached.height = image.height;
				cached.handle = platform.UploadTexture(image.width, image.height, image.rgba, image.sampler);
			}
		}
		std::erase_if(cache.entries, [&platform, pass](const auto& entry) {
			if (entry.second.seen == pass) return false;
			if (entry.second.handle >= 0) {
				platform.UnloadTexture(entry.second.handle);
			}
			return true;
		});
	});

	// The drawing side of mesh, animation-set and shader Assets, like SyncTextureCache: load an Asset not seen before
	// through the platform, and free what belongs to an Asset that is gone. Models and clips load by the Asset's path
	// (the full MeshAsset is the Renderer's); shaders from their stage files in the platform's shader directory.
	RegisterAssetCacheSync<MeshCache, assets::MeshBounds>(
		world,
		"SyncMeshCache",
		[](platform::Platform& p, const flecs::entity mesh) { return p.LoadMesh(mesh.get<assets::AssetPath>().path); },
		[](platform::Platform& p, const int handle) { p.UnloadMesh(handle); }
	);
	RegisterAssetCacheSync<AnimationSetCache, assets::AnimationClips>(
		world,
		"SyncAnimationSetCache",
		[](platform::Platform& p, const flecs::entity set) {
			return p.LoadSkeletalAnimationSet(set.get<assets::AssetPath>().path);
		},
		[](platform::Platform& p, const int handle) { p.UnloadSkeletalAnimationSet(handle); }
	);
	RegisterAssetCacheSync<ShaderCache, assets::ShaderSource>(
		world,
		"SyncShaderCache",
		[](platform::Platform& p, const flecs::entity shader) {
			const std::string dir = p.ShaderDirectory();
			std::vector<platform::ShaderStage> resolved;
			for (const auto& stage : shader.get<assets::ShaderSource>().stages) {
				resolved.push_back({.type = stage.type, .path = dir + "/" + stage.path});
			}
			return p.LoadShader(resolved);
		},
		[](platform::Platform& p, const int handle) { p.UnloadShader(handle); }
	);
	// Fonts load by the Asset's path for the UI flush's DrawText.
	RegisterAssetCacheSync<FontCache, font::FontMetrics>(
		world,
		"SyncFontCache",
		[](platform::Platform& p, const flecs::entity f) { return p.LoadFont(f.get<assets::AssetPath>().path); },
		[](platform::Platform& p, const int handle) { p.UnloadFont(handle); }
	);

	// The drawing side of runtime mesh Assets, like SyncTextureCache: upload a mesh not seen before, rewrite the colors
	// and UVs of one whose version moved (its positions and indices are fixed), and free the GPU mesh of an Asset that
	// is gone.
	world.system<const assets::MeshData>("SyncDynamicMeshCache").kind(flecs::PreStore).run([](flecs::iter& it) {
		auto& cache = it.world().get_mut<DynamicMeshCache>();
		auto& platform = *it.world().get<platform::PlatformRef>().ptr;
		const uint64_t pass = ++cache.pass;
		while (it.next()) {
			const auto meshes = it.field<const assets::MeshData>(0);
			for (const auto i : it) {
				const assets::MeshData& mesh = meshes[i];
				auto [entry, added] = cache.entries.try_emplace(it.entity(i).id());
				DynamicMeshCache::Entry& cached = entry->second;
				cached.seen = pass;
				if (added) {
					cached.version = mesh.version;
					cached.handle = platform.UploadDynamicMesh(mesh.positions, mesh.indices, mesh.colors, mesh.uvs);
					continue;
				}
				if (cached.version == mesh.version) continue;
				cached.version = mesh.version;
				if (cached.handle < 0) continue;
				platform.UpdateDynamicMeshUVs(cached.handle, mesh.uvs);
				platform.UpdateDynamicMeshColors(cached.handle, mesh.colors);
			}
		}
		std::erase_if(cache.entries, [&platform, pass](const auto& entry) {
			if (entry.second.seen == pass) return false;
			if (entry.second.handle >= 0) {
				platform.UnloadDynamicMesh(entry.second.handle);
			}
			return true;
		});
	});

	// Sets the view and projection matrices for subsequent render calls
	std::ignore =
		world.system("Render3DBegin")
			.kind(flecs::OnStore)
			.run([camera_query](const flecs::iter& it) {
				const auto& platform_ref = it.world().get<platform::PlatformRef>();
				auto& state = it.world().get_mut<Render3DState>();
				state.active = false;

				// Reset the per-frame queue, stats and cull frustum before primitives enqueue.
				it.world().get_mut<RenderQueue>().commands.clear();
				auto& stats = it.world().get_mut<RenderStats>();
				stats.queued = 0;
				stats.culled = 0;
				stats.queued_quads = 0;
				stats.queued_cubes = 0;
				stats.queued_spheres = 0;
				stats.queued_capsules = 0;
				stats.queued_meshes = 0;
				// Bump the render frame generation so each enqueuer thread registers itself once.
				g_render_frame_gen.fetch_add(1, std::memory_order_relaxed);
				g_render_threads_active.store(0, std::memory_order_relaxed);
				auto& cull = it.world().get_mut<CameraFrustum>();
				cull.valid = false;

				if (!camera_query.is_true()) {
					if (!cull.warned_no_camera) {
						cull.warned_no_camera = true;
						ecs::Log(it.world()).warn("[Render3DBegin] No camera found; skipping 3D pass");
					}
					return;
				}
				cull.warned_no_camera = false;

				const auto camera = camera_query.first();
				const auto eye = camera.get<const spatial::WorldTransform>();
				const auto cam = camera.get<const Camera>();
				const flecs::entity target_ent = camera.target<const LookAt>();
				const auto* target = target_ent ? target_ent.try_get<const spatial::WorldTransform>() : nullptr;

				const glm::vec3 aim = target
										  ? target->position
										  : eye.position + glm::vec3(eye.matrix * glm::vec4(0.0F, 0.0F, -1.0F, 0.0F));
				const float width = static_cast<float>(platform_ref.ptr->Width());
				const float height = static_cast<float>(platform_ref.ptr->Height());
				const float aspect = height > 0.0F ? width / height : cam.aspect_ratio;
				const bool orthographic = cam.projection == Projection::Orthographic;
				platform_ref.ptr->BeginMode3D({
					.position = eye.position,
					.target = aim,
					.up = cam.up,
					.fov_y = cam.fov,
					.projection = orthographic ? platform::CameraProjection::Orthographic
											   : platform::CameraProjection::Perspective,
					.ortho_size = cam.ortho_size,
				});
				state.active = true;
				state.eye = eye.position;

				// Build the cull frustum from the same view/projection the backend will use.
				const glm::mat4 view = glm::lookAt(eye.position, aim, cam.up);
				const glm::mat4 proj = BuildProjection(cam, aspect);
				cull.frustum.FromViewProj(proj * view);
				cull.valid = true;

				g_render_begin_time = std::chrono::steady_clock::now();

				// When multi-camera is supported, use this query and add render targets
				/*
				bool opened = false;
				camera_query.run([&](flecs::iter& camera_it) {
					while (camera_it.next()) {
						if (opened) break;
						const auto eye = camera_it.field<const spatial::WorldTransform>(0);
						const auto cam = camera_it.field<const Camera>(1);
						// field 3 is the optional LookAt target's WorldTransform
						const bool has_target = camera_it.is_set(3);
						for (const auto row : camera_it) {
							if (opened) break;
							// Aim at the LookAt target, or along the camera's own forward when it has none.
							const glm::vec3 aim =
								has_target ? camera_it.field<const spatial::WorldTransform>(3)[row].position
										   : eye[row].position
												 + glm::vec3(eye[row].matrix * glm::vec4(0.0F, 0.0F, -1.0F, 0.0F));
							platform_ref.ptr->BeginMode3D({eye[row].position, aim, cam[row].up, cam[row].fov});
							state.active = true;
							opened = true;
						}
					}
				});
				*/
			})
			.add<scene::GameScene>();

	const auto light_query = world.query_builder<const DirectionalLight>().build();
	const auto point_light_query = world.query_builder<const PointLight, const spatial::WorldTransform>().build();

	// === SYSTEM: Upload scene lighting ===
	std::ignore =
		world.system("RenderLightingUpload")
			.kind(flecs::OnStore)
			.run([light_query, point_light_query](const flecs::iter& it) {
				const auto& platform_ref = it.world().get<platform::PlatformRef>();
				if (!it.world().get<Render3DState>().active) return;
				platform::LightParams params;
				if (const auto light = light_query.first()) {
					const auto& dl = light.get<const DirectionalLight>();
					params.direction = dl.direction;
					params.light_color = dl.color;
					params.light_intensity = dl.intensity;
					params.specular_strength = dl.specular_strength;
					params.shininess = dl.shininess;
					params.shadows_enabled = dl.casts_shadows;
					params.shadow_ground_y = dl.shadow_ground_y;
					params.shadow_color = dl.shadow_color;
				}
				if (it.world().has<AmbientLight>()) {
					const auto& al = it.world().get<AmbientLight>();
					params.ambient_color = al.color;
					params.ambient_intensity = al.intensity;
				}
				auto& lights = it.world().get_mut<PointLightQueue>().lights;
				lights.clear();
				point_light_query.each(
					[&lights](const flecs::entity e, const PointLight& pl, const spatial::WorldTransform& wt) {
						lights.push_back({
							.id = e.id(),
							.position = wt.position,
							.color = pl.color,
							.intensity = pl.intensity,
							.constant = pl.constant,
							.linear = pl.linear,
							.quadratic = pl.quadratic,
							.range = EffectiveRange(pl),
						});
					}
				);
				const platform::LightingStats lighting = platform_ref.ptr->SetLighting(params, lights);

				auto& stats = it.world().get_mut<RenderStats>();
				stats.lights = static_cast<int>(lights.size());
				stats.lights_visible = lighting.visible;
				stats.lights_dropped = lighting.dropped;
				stats.lights_cluster_dropped = lighting.cluster_dropped;
				stats.light_cluster_ms = lighting.cluster_ms;
				LogLightOverflow(it.world(), lighting, stats.lights);
			})
			.add<scene::GameScene>();

	// === SYSTEMS: Enqueue primitives (batched + GPU-instanced at flush) ===
	// Cube / sphere / quad map 1:1 to a built-in unit mesh; their component drives only the local
	// scale. The systems enqueue a draw command (frustum-culled) instead of issuing a draw call, so
	// thousands of identical primitives collapse into a single instanced draw at flush time.
	RegisterPrimitiveEnqueuer<CubePrimitive>(
		world,
		"RenderCubes",
		"RenderEnqueue::Cubes",
		platform::PrimitiveShape::Cube,
		0.8660254F, // unit cube half-diagonal (sqrt(3)/2)
		[](const glm::mat4& m, const CubePrimitive& cube) { return m * glm::scale(glm::mat4(1.0F), cube.size); },
		&RenderStats::queued_cubes
	);
	RegisterPrimitiveEnqueuer<SpherePrimitive>(
		world,
		"RenderSpheres",
		"RenderEnqueue::Spheres",
		platform::PrimitiveShape::Sphere,
		1.0F,
		[](const glm::mat4& m, const SpherePrimitive& sphere) {
			return m * glm::scale(glm::mat4(1.0F), glm::vec3(sphere.radius));
		},
		&RenderStats::queued_spheres
	);
	RegisterPrimitiveEnqueuer<QuadPrimitive>(
		world,
		"RenderQuads",
		"RenderEnqueue::Quads",
		platform::PrimitiveShape::Plane,
		0.7071068F, // unit plane half-diagonal (sqrt(2)/2)
		[](const glm::mat4& m, const QuadPrimitive& quad) {
			return m * glm::scale(glm::mat4(1.0F), glm::vec3(quad.size.x, 1.0F, quad.size.y));
		},
		&RenderStats::queued_quads
	);

	// Capsule is three unit meshes (cylinder body + two hemisphere caps), so it enqueues three
	// commands per entity, mirroring the backend's immediate-mode capsule assembly.
	std::ignore =
		world.system<const spatial::WorldTransform, const CapsulePrimitive>("RenderCapsules")
			.kind(flecs::OnStore)
			.with<RenderWith>(flecs::Wildcard)
			.optional()
			.self()
			.up()
			.without<Translucent>()
			.each([](const flecs::iter& it,
					 const size_t i,
					 const spatial::WorldTransform& wt,
					 const CapsulePrimitive& cap) {
				if (!it.world().get<Render3DState>().active) return;
				auto& queue = it.world().get_mut<RenderQueue>();
				auto& stats = it.world().get_mut<RenderStats>();
				const auto& cull = it.world().get<CameraFrustum>();
				auto* p = it.world().get<platform::PlatformRef>().ptr;
				const auto mat = ResolveDrawMaterial(it.entity(i));

				const float half = cap.height * 0.5F;
				const glm::mat4 body = wt.matrix
									   * glm::translate(glm::mat4(1.0F), {0.0F, -half, 0.0F})
									   * glm::scale(glm::mat4(1.0F), {cap.radius, cap.height, cap.radius});
				const glm::mat4 top = wt.matrix
									  * glm::translate(glm::mat4(1.0F), {0.0F, half, 0.0F})
									  * glm::scale(glm::mat4(1.0F), glm::vec3(cap.radius));
				const glm::mat4 bottom = wt.matrix
										 * glm::translate(glm::mat4(1.0F), {0.0F, -half, 0.0F})
										 * glm::scale(glm::mat4(1.0F), glm::vec3(cap.radius));

				EnqueuePrimitive(*p, platform::PrimitiveShape::Cylinder, 1.4142136F, body, mat, queue, stats, cull);
				EnqueuePrimitive(*p, platform::PrimitiveShape::Sphere, 1.0F, top, mat, queue, stats, cull);
				EnqueuePrimitive(*p, platform::PrimitiveShape::Sphere, 1.0F, bottom, mat, queue, stats, cull);
				stats.queued_capsules += 3; // three sub-primitives per capsule
			})
			.add<scene::GameScene>();

	// Loaded models: one queued command per entity, so copies of a model instance at the flush. Custom-shader and
	// wireframe models draw directly, since the batch can't instance them. Skinned models are left to
	// RenderSkinnedMeshes below.
	world.system<const spatial::WorldTransform>("RenderMeshes")
		.with<UseMesh>(flecs::Wildcard) // field 1: self or inherited through IsA, one target per table
		.without<animation::UseAnimationSet>(flecs::Wildcard)
		.kind(flecs::OnStore)
		.with<RenderWith>(flecs::Wildcard)
		.optional()
		.self()
		.up()
		.without<Translucent>()
		.run([](flecs::iter& it) {
			profiling::Zone _zone{"RenderEnqueue::Meshes"};
			const auto world = it.world();
			const bool active = world.get<Render3DState>().active;
			const auto& cull = world.get<CameraFrustum>();
			auto& platform = *world.get<platform::PlatformRef>().ptr;
			auto& queue = world.get_mut<RenderQueue>();
			auto& stats = world.get_mut<RenderStats>();

			while (it.next()) {
				if (!active || it.count() == 0 || !HasMaterialSource(it.entity(0))) continue;
				const auto wt = it.field<const spatial::WorldTransform>(0);
				const int model = world.get<MeshCache>().HandleOf(it.pair(1).second());
				if (model < 0) continue;

				// The pairs that pick a material entity (RenderWith, ChildOf) are the same for the whole table, so
				// only an inline Material differs per entity.
				const bool inline_material = it.entity(0).has<Material>();
				const platform::DrawMaterial shared =
					inline_material ? platform::DrawMaterial{} : ResolveDrawMaterial(it.entity(0));

				for (const auto i : it) {
					const flecs::entity entity = it.entity(i);
					const glm::mat4& transform = wt[i].matrix;
					if (IsModelCulled(platform, cull, model, transform, entity.try_get<FrustumCullRadius>())) {
						++stats.culled;
						continue;
					}
					const platform::DrawMaterial material = inline_material ? ResolveDrawMaterial(entity) : shared;
					if (material.shader >= 0 || material.wireframe) {
						platform.DrawMesh(model, transform, material);
						continue;
					}
					queue.commands.push_back({.model = model, .transform = transform, .material = material});
					++stats.queued;
					++stats.queued_meshes;
				}
			}
		})
		.add<scene::GameScene>();
	// Skinned models: a UseMesh plus a UseAnimationSet pair, drawn at the AnimationPlayer's clip and time
	// (clip 0 at time 0 without a player). An unbound player (clip_index -1) shows the first clip too.
	world.system<const spatial::WorldTransform>("RenderSkinnedMeshes")
		.with<UseMesh>(flecs::Wildcard)                    // field 1
		.with<animation::UseAnimationSet>(flecs::Wildcard) // field 2
		.kind(flecs::OnStore)
		.without<Translucent>()
		.each([](flecs::iter& it, const size_t i, const spatial::WorldTransform& wt) {
			const flecs::world world = it.world();
			const int mesh = world.get<MeshCache>().HandleOf(it.pair(1).second());
			const int set = world.get<AnimationSetCache>().HandleOf(it.pair(2).second());
			if (mesh < 0 || set < 0) return;
			const auto material = ResolveDrawable(it.entity(i), wt);
			if (!material) return;
			const platform::SkeletalPose pose = PoseOf(it.entity(i));
			world.get<platform::PlatformRef>().ptr->DrawSkinnedMesh(mesh, set, pose, wt.matrix, *material);
		})
		.add<scene::GameScene>();
	// Runtime meshes: a UseMesh pair targeting a mesh Asset SyncDynamicMeshCache uploaded, drawn directly. A model
	// file's target has no entry there, so RenderMeshes draws it instead; one target per table, so it's checked once.
	world.system<const spatial::WorldTransform>("RenderDynamicMeshes")
		.with<UseMesh>(flecs::Wildcard) // field 1: self or inherited through IsA, one target per table
		.without<animation::UseAnimationSet>(flecs::Wildcard)
		.kind(flecs::OnStore)
		.without<Translucent>()
		.run([](flecs::iter& it) {
			const auto world = it.world();
			auto& platform = *world.get<platform::PlatformRef>().ptr;
			while (it.next()) {
				const int mesh = world.get<DynamicMeshCache>().HandleOf(it.pair(1).second());
				if (mesh < 0) continue;
				const auto wt = it.field<const spatial::WorldTransform>(0);
				for (const auto i : it) {
					if (const auto material = ResolveDrawable(it.entity(i), wt[i])) {
						platform.DrawDynamicMesh(mesh, wt[i].matrix, *material);
					}
				}
			}
		})
		.add<scene::GameScene>();

	// === SYSTEM: Draw the frame's queued 3D lines ===
	// Inside the open pass, with the opaque geometry and before Render3DTranslucent: lines write depth like any opaque
	// draw, so a Translucent entity in front blends over a line behind it instead of the line drawing over it. The
	// depth test hides the parts behind drawn geometry whatever the draw order. Not scoped to GameScene: it must clear
	// the queue in every scene, or lines pushed while no pass opens pile up.
	std::ignore = world.system("Render3DLines").kind(flecs::OnStore).run([](const flecs::iter& it) {
		auto& queue = it.world().get_mut<LineQueue>();
		if (it.world().get<Render3DState>().active) {
			auto& platform = *it.world().get<platform::PlatformRef>().ptr;
			for (const Line3D& line : queue.lines) {
				platform.DrawLine3D(line.from, line.to, line.color);
			}
		}
		queue.lines.clear();
	});

	// === SYSTEM: Flush the render queue as GPU-instanced batches ===
	std::ignore = world.system("Render3DFlush")
					  .kind(flecs::OnStore)
					  .run([](const flecs::iter& it) {
						  profiling::Zone _zone{"Render3DFlush"};
						  auto& queue = it.world().get_mut<RenderQueue>();
						  auto& stats = it.world().get_mut<RenderStats>();
						  const auto flush_start = std::chrono::steady_clock::now();
						  stats.enqueue_ms =
							  std::chrono::duration<double, std::milli>(flush_start - g_render_begin_time).count();
						  const bool active = it.world().get<Render3DState>().active;
						  if (active && !queue.commands.empty()) {
							  const auto& platform_ref = it.world().get<platform::PlatformRef>();
							  platform::BatchStats batch;
							  {
								  profiling::Zone _batch_zone{"Render3DFlush::SubmitBatch"};
								  batch = platform_ref.ptr->SubmitBatch(queue.commands);
							  }
							  stats.draw_calls = batch.draw_calls;
							  stats.instances = batch.instances;
							  stats.group_ms = batch.group_ms;
							  stats.draw_ms = batch.draw_ms;
						  }
						  else {
							  stats.draw_calls = 0;
							  stats.instances = 0;
							  stats.group_ms = 0.0;
							  stats.draw_ms = 0.0;
						  }
						  queue.commands.clear();
					  })
					  .add<scene::GameScene>();

	// === SYSTEM: Translucent pass ===
	// Draws every Translucent entity after all opaque geometry (registered after Render3DFlush, so it runs after the
	// batch), farthest from the camera first, with depth writes off. Translucent entities are
	// few, so each is a direct draw: the instanced batch groups by state and would lose the order.
	const auto translucent_query = world.query_builder<const spatial::WorldTransform>().with<Translucent>().build();
	std::ignore = world.system("Render3DTranslucent")
					  .kind(flecs::OnStore)
					  .run([translucent_query](const flecs::iter& it) {
						  const auto& state = it.world().get<Render3DState>();
						  if (!state.active) return;
						  std::vector<TranslucentDraw> draws;
						  translucent_query.each([&draws](const flecs::entity e, const spatial::WorldTransform& wt) {
							  if (auto draw = CollectTranslucentDraw(e, wt)) {
								  draws.push_back(*draw);
							  }
						  });
						  SortBackToFront(draws, state.eye);
						  auto& platform = *it.world().get<platform::PlatformRef>().ptr;
						  for (const auto& draw : draws) {
							  DrawTranslucent(platform, draw);
						  }
					  })
					  .add<scene::GameScene>();

	// === SYSTEM: Close the 3D pass ===
	std::ignore = world.system("Render3DEnd")
					  .kind(flecs::OnStore)
					  .run([](const flecs::iter& it) {
						  auto& state = it.world().get_mut<Render3DState>();
						  if (state.active) {
							  const auto& platform_ref = it.world().get<platform::PlatformRef>();
							  platform_ref.ptr->EndMode3D();
						  }
						  state.active = false;
					  })
					  .add<scene::GameScene>();

	// === Emit render pipeline metrics ===
	// Runs PostFrame so plots reflect the fully-flushed frame state. All values are read from the
	// RenderStats singleton (already written by Render3DFlush / enqueue systems) and the platform
	// FPS/DeltaTime API, so this adds zero compute cost to the hot path. RegisterStatsEmitter owns
	// the ProfileStats entity + plumbing; ProfilerModule flushes it each frame.
	std::ignore =
		profiling::RegisterStatsEmitter(
			world,
			"RenderStatsPlot",
			[](const flecs::world& w, profiling::ProfileStats& stats) {
				const auto& rs = w.get<RenderStats>();
				const auto* platform = w.get<platform::PlatformRef>().ptr;

				// FPS and frame time — the top-level frame budget indicators.
				stats.Plot("RenderModule", "render.fps", static_cast<int64_t>(platform ? platform->Fps() : 0));
				stats.Plot(
					"RenderModule",
					"render.frame_ms",
					static_cast<double>(platform ? platform->DeltaTime() * 1000.0f : 0.0f)
				);

				// Per-type entity counts in the render queue this frame.
				stats.Plot("RenderModule", "render.queued.total", static_cast<int64_t>(rs.queued));
				stats.Plot("RenderModule", "render.queued.quads", static_cast<int64_t>(rs.queued_quads));
				stats.Plot("RenderModule", "render.queued.cubes", static_cast<int64_t>(rs.queued_cubes));
				stats.Plot("RenderModule", "render.queued.spheres", static_cast<int64_t>(rs.queued_spheres));
				stats.Plot("RenderModule", "render.queued.capsules", static_cast<int64_t>(rs.queued_capsules));
				stats.Plot("RenderModule", "render.queued.meshes", static_cast<int64_t>(rs.queued_meshes));
				stats.Plot("RenderModule", "render.culled", static_cast<int64_t>(rs.culled));

				// CPU timing breakdown: enqueue → group → draw.
				stats.Plot("RenderModule", "render.enqueue_ms", rs.enqueue_ms);
				stats.Plot("RenderModule", "render.group_ms", rs.group_ms);
				stats.Plot("RenderModule", "render.draw_ms", rs.draw_ms);

				// Point lights: what the scene holds, what the frame evaluates, and what it costs to cluster them.
				stats.Plot("RenderModule", "render.lights.total", static_cast<int64_t>(rs.lights));
				stats.Plot("RenderModule", "render.lights.visible", static_cast<int64_t>(rs.lights_visible));
				stats.Plot("RenderModule", "render.lights.dropped", static_cast<int64_t>(rs.lights_dropped));
				stats.Plot(
					"RenderModule",
					"render.lights.cluster_dropped",
					static_cast<int64_t>(rs.lights_cluster_dropped)
				);
				stats.Plot("RenderModule", "render.lights.cluster_ms", rs.light_cluster_ms);

				// Draw calls, instance count, and thread participation.
				stats.Plot("RenderModule", "render.draw_calls", static_cast<int64_t>(rs.draw_calls));
				stats.Plot("RenderModule", "render.instances", static_cast<int64_t>(rs.instances));
				stats.Plot(
					"RenderModule",
					"render.enqueue_threads",
					g_render_threads_active.load(std::memory_order_relaxed)
				);
			}
		).add<scene::GameScene>();

	ecs::Log(world).info("[RenderModule] Registered render systems with Flecs");
}

} // namespace engine::render
