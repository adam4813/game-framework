#include "render_extraction.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "camera_projection.hpp"
#include "engine/animation/animation.hpp"
#include "engine/assets/assets.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/font/font.hpp"
#include "engine/profiling/profiling.hpp"
#include "engine/spatial/spatial.hpp"
#include "engine/window/window.hpp"
#include "line_queue.hpp"
#include "point_light_range.hpp"
#include "render_components.hpp"
#include "render_frame.hpp"
#include "render_helpers.hpp"
#include "render_module.hpp"
#include "render_settings.hpp"
#include "shadow_debug.hpp"
#include "spot_cone.hpp"

namespace engine::render {

namespace {

// A model part's own material Asset as the frame holds it: its index into RenderFrame::materials (kNoPartMaterial for
// none) and kTranslucent when its glTF material blends.
struct PartEntry {
	uint32_t material{kNoPartMaterial};
	uint32_t translucent{0};
};

// Singleton: this Frame's index into RenderFrame::materials of each shared material source (a RenderWith target, or
// 0 for an entity with none) and of each model part's material Asset, so each is resolved once per Frame. Cleared
// with the frame. `parts` is scratch for one mesh table's part entries.
struct MaterialIndexCache {
	std::unordered_map<flecs::entity_t, uint32_t> indices;
	std::vector<PartEntry> parts;
};

uint32_t MaterialFlags(const assets::Material& m) {
	uint32_t flags = 0;
	if (m.cast_shadow) flags |= draw_flags::kCastsShadow;
	if (m.double_sided) flags |= draw_flags::kDoubleSided;
	if (m.unlit) flags |= draw_flags::kUnlit;
	return flags;
}

// The surface shader interface of `material`'s shader, or null: the standard shader, or one its manifest doesn't list.
const assets::SurfaceInterface* InterfaceOf(const flecs::world& world, const RenderMaterial& material) {
	if (material.surface_shader == 0) return nullptr;
	return world.entity(material.surface_shader).try_get<assets::SurfaceInterface>();
}

// What `source` sets on the surface shader of `material` (whose interface is `surface`): its flags as the entry's bits,
// the Asset of each of the entry's own textures, and each of the entry's params (the SurfaceInputs value, else the
// default) appended to the frame's surface_params.
void ResolveSurfaceInputs(
	const flecs::entity source,
	const assets::SurfaceInterface& surface,
	RenderMaterial& material,
	RenderFrame& frame
) {
	for (std::size_t i = 0; i < surface.roles.size() && i < material.textures.size(); ++i) {
		material.textures[i] = source.target(surface.roles[i]).id();
	}
	const auto* inputs = source.try_get<assets::SurfaceInputs>();
	const auto& entry = surface.entry;
	material.own_flags = 0;
	if (inputs != nullptr) {
		for (const std::string& flag : inputs->flags) {
			if (const auto found = std::ranges::find(entry.flags, flag); found != entry.flags.end()) {
				material.own_flags |= 1U << static_cast<uint32_t>(found - entry.flags.begin());
			}
		}
	}
	material.first_param = static_cast<uint32_t>(frame.surface_params.size());
	material.param_count = static_cast<uint32_t>(entry.params.size());
	for (const gfx::ManifestParam& param : entry.params) {
		glm::vec4 value = param.value;
		if (inputs != nullptr) {
			const auto set = std::ranges::find(inputs->params, param.name, &assets::SurfaceParam::name);
			if (set != inputs->params.end()) value = set->value;
		}
		frame.surface_params.push_back(value);
	}
}

// The roles of material source `source` (inherited ones included) with `fields` as its Material. What it sets on its
// surface shader is left to ResolveSurfaceInputs.
RenderMaterial MaterialOf(const flecs::entity source, const assets::Material& fields) {
	return {
		.fields = fields,
		.albedo = source.target<assets::Albedo>().id(),
		.normal_map = source.target<assets::NormalMap>().id(),
		.orm_map = source.target<assets::OrmMap>().id(),
		.emissive_map = source.target<assets::EmissiveMap>().id(),
		.surface_shader = source.target<assets::UseShader>().id(),
	};
}

// MaterialOf, with what `source` sets on its surface shader.
RenderMaterial ResolvedMaterialOf(const flecs::entity source, const assets::Material& fields, RenderFrame& frame) {
	RenderMaterial material = MaterialOf(source, fields);
	if (const auto* surface = InterfaceOf(source.world(), material)) {
		ResolveSurfaceInputs(source, *surface, material, frame);
	}
	return material;
}

// What an item with no material source draws with: plain white, lit, as such a shape has always drawn.
const RenderMaterial kNoMaterial{.fields = {.color = {.r = 255, .g = 255, .b = 255, .a = 255}}};

uint32_t PushMaterial(RenderFrame& frame, const RenderMaterial& material) {
	frame.materials.push_back(material);
	return static_cast<uint32_t>(frame.materials.size() - 1);
}

// How one matched table's entities pick their material. An inline Material is a column, so each entity gets its own
// entry; otherwise the material source (RenderWith, or the parent's) is a pair in the table's type, so the whole table
// shares one entry, resolved once per Frame.
struct TableMaterial {
	const assets::Material* column{nullptr}; // the inline Material column, or null for a shared source
	RenderMaterial roles{};          // an inline material's roles, the same for the whole table
	// An inline material's surface shader interface: its SurfaceInputs are a column, so each row resolves its own.
	const assets::SurfaceInterface* surface{nullptr};
	const flecs::iter* iter{nullptr};
	uint32_t shared{0};              // the shared source's index
	uint32_t shared_flags{0};
	bool has_source{true}; // false when the table has neither an inline Material nor a material source

	TableMaterial(const flecs::iter& it, const int8_t material_field, RenderFrame& frame, MaterialIndexCache& cache) {
		const flecs::entity first = it.entity(0);
		if (it.is_set(material_field)) {
			column = &it.field<const assets::Material>(material_field)[0];
			roles = MaterialOf(first, {});
			surface = InterfaceOf(it.world(), roles);
			iter = &it;
			return;
		}
		const flecs::entity source = MaterialSourceOf(first);
		has_source = source.is_valid();
		const auto* fields = source.is_valid() ? source.try_get<assets::Material>() : nullptr;
		const assets::Material resolved = fields != nullptr ? *fields : assets::Material{};
		shared_flags = MaterialFlags(resolved);
		const auto [entry, added] = cache.indices.try_emplace(source.is_valid() ? source.id() : 0);
		if (added) {
			entry->second =
				PushMaterial(frame, fields != nullptr ? ResolvedMaterialOf(source, resolved, frame) : kNoMaterial);
		}
		shared = entry->second;
	}

	struct Row {
		uint32_t index{0}; // into RenderFrame::materials
		uint32_t flags{0}; // the material's draw_flags
	};

	// Row `i`'s material, pushing an inline one onto the frame.
	Row Of(const size_t i, RenderFrame& frame) const {
		if (column == nullptr) return {.index = shared, .flags = shared_flags};
		RenderMaterial material = roles;
		material.fields = column[i];
		if (surface != nullptr) {
			ResolveSurfaceInputs(iter->entity(i), *surface, material, frame);
		}
		return {.index = PushMaterial(frame, material), .flags = MaterialFlags(column[i])};
	}
};

// A shape's own size (DrawItem::shape_size) and the radius of the sphere around it, before the transform.
struct ShapeExtent {
	glm::vec3 size{0.0F};
	float radius{0.0F};
};

// Registers the system `name` that adds one DrawItem of `shape` per entity holding TPrim. `extent` maps the component
// to its ShapeExtent. Every shape is centered on its entity's origin.
template<typename TPrim, typename Extent>
void RegisterShapeExtraction(const flecs::world& world, const char* name, const DrawShape shape, Extent extent) {
	world.system<const spatial::WorldTransform, const TPrim>(name)
		.template with<const assets::Material>()
		.self()
		.optional() // field 2: an inline Material
		.template with<assets::Translucent>()
		.optional() // field 3
		.template without<Hidden>()
		.self()
		.up(flecs::ChildOf)
		.kind(flecs::OnStore)
		.run([shape, extent](flecs::iter& it) {
			profiling::Zone _zone{"RenderExtract::Shapes"};
			auto& frame = it.stage().get_mut<RenderFrame>();
			auto& cache = it.stage().get_mut<MaterialIndexCache>();
			while (it.next()) {
				const auto wt = it.field<const spatial::WorldTransform>(0);
				const auto prim = it.field<const TPrim>(1);
				const TableMaterial material(it, 2, frame, cache);
				const uint32_t translucent = it.is_set(3) ? draw_flags::kTranslucent : 0U;
				for (const auto i : it) {
					const ShapeExtent e = extent(prim[i]);
					const glm::mat4& transform = wt[i].matrix;
					const TableMaterial::Row row = material.Of(i, frame);
					frame.draws.push_back({
						.shape = shape,
						.shape_size = e.size,
						.material = row.index,
						.transform = transform,
						.bounds =
							{.center = glm::vec3(transform[3]), .radius = e.radius * spatial::MaxAxisScale(transform)},
						.flags = row.flags | translucent,
						.entity = it.entity(i).id(),
					});
				}
			}
		})
		.template add<ecs::GameScene>();
}

// The sphere around local box `box` once `transform` places it.
DrawBounds BoundsOf(const assets::MeshBounds& box, const glm::mat4& transform) {
	return {
		.center = glm::vec3(transform * glm::vec4((box.min + box.max) * 0.5F, 1.0F)),
		.radius = glm::length(box.max - box.min) * 0.5F * spatial::MaxAxisScale(transform),
	};
}

// The sphere around model-space sphere `sphere` once `transform` places it.
DrawBounds BoundsOf(const animation::PoseBounds& sphere, const glm::mat4& transform) {
	return {
		.center = glm::vec3(transform * glm::vec4(sphere.center, 1.0F)),
		.radius = sphere.radius * spatial::MaxAxisScale(transform),
	};
}

// A posed model's skins entry, its joints appended to the frame's joint_matrices.
SkinPose SkinEntryOf(
	const flecs::entity_t entity,
	const flecs::entity_t mesh,
	const animation::SkeletonPose& pose,
	RenderFrame& frame
) {
	const SkinPose skin{
		.entity = entity,
		.mesh = mesh,
		.joint_offset = static_cast<uint32_t>(frame.joint_matrices.size()),
		.joint_count = static_cast<uint32_t>(pose.joints.size()),
		.pose_version = pose.version,
	};
	for (const glm::mat4& joint : pose.joints) {
		frame.joint_matrices.push_back(ToJointMatrix(joint));
	}
	return skin;
}

// The entries of every part of `parts`, each material Asset pushed onto the frame once per Frame.
void ResolvePartMaterials(
	const flecs::world& stage,
	const assets::MeshParts& parts,
	RenderFrame& frame,
	MaterialIndexCache& cache,
	std::vector<PartEntry>& out
) {
	out.clear();
	for (const assets::MeshPart& part : parts.parts) {
		PartEntry entry;
		const flecs::entity asset = part.material != 0 ? stage.entity(part.material) : flecs::entity{};
		const auto* fields = asset.is_valid() && asset.is_alive() ? asset.try_get<assets::Material>() : nullptr;
		if (fields != nullptr) {
			const auto [index, added] = cache.indices.try_emplace(asset.id());
			if (added) {
				index->second = PushMaterial(frame, ResolvedMaterialOf(asset, *fields, frame));
			}
			entry.material = index->second;
			entry.translucent = asset.has<assets::Translucent>() ? draw_flags::kTranslucent : 0U;
		}
		out.push_back(entry);
	}
}

void RegisterMeshExtraction(const flecs::world& world) {
	// One item per mesh part. A runtime mesh has one part, and its version is in the asset list. Like today's draw
	// systems, a model with no material source isn't drawn, nor a skinned one whose animation set has no clips. A
	// posed model gets one skins entry, which all its parts share.
	world.system<const spatial::WorldTransform>("ExtractMeshes")
		.with<UseMesh>(flecs::Wildcard) // field 1: self or inherited through IsA, one target per table
		.with<animation::UseAnimationSet>(flecs::Wildcard)
		.optional() // field 2: skinned
		.with<const assets::Material>()
		.self()
		.optional() // field 3
		.with<assets::Translucent>()
		.optional() // field 4
		.with<const animation::SkeletonPose>()
		.self()
		.optional() // field 5
		.without<Hidden>()
		.self()
		.up(flecs::ChildOf)
		.kind(flecs::OnStore)
		.run([](flecs::iter& it) {
			profiling::Zone _zone{"RenderExtract::Meshes"};
			auto& frame = it.stage().get_mut<RenderFrame>();
			auto& cache = it.stage().get_mut<MaterialIndexCache>();
			while (it.next()) {
				const flecs::entity mesh = it.pair(1).second();
				const auto* parts = mesh.try_get<assets::MeshParts>();
				if (parts == nullptr || parts->parts.empty()) continue; // a model file that failed to load
				if (it.is_set(2)) {
					const auto* clips = it.pair(2).second().try_get<assets::AnimationClips>();
					if (clips == nullptr || clips->clips.empty()) continue; // a set that failed to load
				}
				const auto wt = it.field<const spatial::WorldTransform>(0);
				const TableMaterial material(it, 3, frame, cache);
				if (!material.has_source) continue;
				const uint32_t translucent = it.is_set(4) ? draw_flags::kTranslucent : 0U;
				std::vector<PartEntry>& part_entries = cache.parts;
				ResolvePartMaterials(it.stage(), *parts, frame, cache, part_entries);
				const animation::SkeletonPose* poses =
					it.is_set(5) ? &it.field<const animation::SkeletonPose>(5)[0] : nullptr;
				for (const auto i : it) {
					const flecs::entity entity = it.entity(i);
					const glm::mat4& transform = wt[i].matrix;
					const TableMaterial::Row row = material.Of(i, frame);
					// A pose PoseSkeletons hasn't sampled yet (version 0) is no pose.
					const animation::SkeletonPose* pose =
						poses != nullptr && poses[i].version != 0 ? &poses[i] : nullptr;
					uint32_t extra = kNoExtra;
					if (pose != nullptr) {
						extra = static_cast<uint32_t>(frame.skins.size());
						frame.skins.push_back(SkinEntryOf(entity.id(), mesh.id(), *pose, frame));
					}
					// Every part of a posed model is bounded by the posed sphere: its bind-pose box no longer holds it.
					const bool posed_bounds = pose != nullptr && pose->bounds.radius > 0.0F;
					for (uint32_t part = 0; part < parts->parts.size(); ++part) {
						frame.draws.push_back({
							.shape = DrawShape::Mesh,
							.mesh = mesh.id(),
							.material = row.index,
							.transform = transform,
							.bounds = posed_bounds ? BoundsOf(pose->bounds, transform)
												   : BoundsOf(parts->parts[part].bounds, transform),
							.flags = row.flags | translucent | part_entries[part].translucent,
							.entity = entity.id(),
							.part = part,
							.extra = extra,
							.part_material = part_entries[part].material,
						});
					}
				}
			}
		})
		.add<ecs::GameScene>();
}

// Singleton: whether a gameplay scene with no Camera has been logged, so it is logged once until a Camera returns.
struct MissingCameraLog {
	bool warned{false};
};

void RegisterViewExtraction(const flecs::world& world) {
	world.component<MissingCameraLog>();
	world.set<MissingCameraLog>({});
	// Cached, so finding the first camera each Frame doesn't evaluate the query afresh; the LookAt target is read from
	// the camera found.
	const auto camera_query = world.query_builder<const spatial::WorldTransform, const Camera>().cached().build();
	world.system("ExtractView")
		.kind(flecs::OnStore)
		.run([camera_query](const flecs::iter& it) {
			profiling::Zone _zone{"RenderExtract::View"};
			const flecs::entity camera = camera_query.first();
			auto& log = it.stage().get_mut<MissingCameraLog>();
			if (!camera) {
				if (!log.warned) {
					log.warned = true;
					ecs::Log(it.stage()).warn("[ExtractView] No camera found; the Frame has no 3D view");
				}
				return;
			}
			log.warned = false;
			const auto& eye = camera.get<const spatial::WorldTransform>();
			const auto& cam = camera.get<const Camera>();
			const glm::vec3 aim = CameraAim(camera, eye);
			const auto [width, height] = it.stage().get<window::Canvas>();
			const float aspect = height > 0 ? static_cast<float>(width) / static_cast<float>(height) : cam.aspect_ratio;
			it.stage().get_mut<RenderFrame>().views.push_back({
				.id = camera.id(),
				.view = glm::lookAt(eye.position, aim, cam.up),
				.proj = BuildProjection(cam, aspect),
				.projection = cam.projection,
				.viewport = {0, 0, width, height},
			});
		})
		.add<ecs::GameScene>();
}

// Compares values rather than watching for sets, so a scene switch that sets the same light changes no version, and a
// write in place isn't missed.
void UpdateEnvironment(const flecs::world& world, RenderEnvironment& drawn) {
	const auto* set = world.try_get<Environment>();
	const Environment authored = set != nullptr ? *set : Environment{};
	const flecs::entity image = world.entity<Environment>().target<EnvironmentImage>();
	const auto* pixels = image.is_valid() ? image.try_get<assets::ImageData>() : nullptr;
	const RenderEnvironment last = drawn;
	drawn = {
		.sky = authored.sky,
		.horizon = authored.horizon,
		.ground = authored.ground,
		.intensity = last.intensity,
		.rotation = authored.rotation,
		.draw_background = last.draw_background,
		.image = pixels != nullptr ? image.id() : 0,
		.image_version = pixels != nullptr ? pixels->version : 0,
		.version = last.version,
	};
	if (drawn != last) ++drawn.version;
	drawn.intensity = authored.intensity;
	drawn.draw_background = authored.draw_background;

	const bool new_image = drawn.image != last.image || drawn.image_version != last.image_version;
	if (new_image && pixels != nullptr && pixels->light.empty()) {
		const auto* file = image.try_get<assets::AssetPath>();
		ecs::Log(world).error(
			"[Render] The environment's image '{}' {}; its gradient lights the scene instead",
			file != nullptr ? file->path : "(runtime image)",
			pixels->width == 0 ? "didn't load" : "isn't a Radiance .hdr"
		);
	}
}

template<typename Light>
flecs::query<const Light, const spatial::WorldTransform> PlacedLightQuery(const flecs::world& world) {
	return world.query_builder<const Light, const spatial::WorldTransform>()
		.template without<Hidden>()
		.self()
		.up(flecs::ChildOf)
		.cached()
		.build();
}

// What a point and a spot light have in common.
RenderLight
PlacedLight(const LightKind kind, const flecs::entity e, const PointLight& pl, const spatial::WorldTransform& wt) {
	return {
		.kind = kind,
		.id = e.id(),
		.position = wt.position,
		.color = pl.color,
		.intensity = pl.intensity,
		.range = EffectiveRange(pl),
		.attenuation = {pl.constant, pl.linear, pl.quadratic},
		.casts_shadows = pl.casts_shadows,
		.shadow_range = ShadowRange(pl),
	};
}

void RegisterLightExtraction(const flecs::world& world) {
	// Cached, like the draw systems' queries, so their Hidden term costs nothing until a Hidden is added or removed.
	const auto directional_query =
		world.query_builder<const DirectionalLight>().without<Hidden>().self().up(flecs::ChildOf).cached().build();
	const auto point_query = PlacedLightQuery<PointLight>(world);
	const auto spot_query = PlacedLightQuery<SpotLight>(world);
	world.system("ExtractLights")
		.kind(flecs::OnStore)
		.run([directional_query, point_query, spot_query](const flecs::iter& it) {
			profiling::Zone _zone{"RenderExtract::Lights"};
			auto& frame = it.stage().get_mut<RenderFrame>();
			UpdateEnvironment(it.stage(), frame.environment);
			directional_query.each([&frame](const flecs::entity e, const DirectionalLight& dl) {
				frame.lights.push_back({
					.kind = LightKind::Directional,
					.id = e.id(),
					.direction = dl.direction,
					.color = dl.color,
					.intensity = dl.intensity,
					.casts_shadows = dl.casts_shadows,
					.shadow_distance = dl.shadow_distance,
				});
			});
			point_query.each([&frame](const flecs::entity e, const PointLight& pl, const spatial::WorldTransform& wt) {
				frame.lights.push_back(PlacedLight(LightKind::Point, e, pl, wt));
			});
			spot_query.each([&frame](const flecs::entity e, const SpotLight& sl, const spatial::WorldTransform& wt) {
				RenderLight light = PlacedLight(LightKind::Spot, e, WithoutCone(sl), wt);
				light.direction = LightDirection(e, wt);
				light.cone = EffectiveCone(sl);
				frame.lights.push_back(light);
			});
		})
		.add<ecs::GameScene>();
}

void RegisterAssetExtraction(const flecs::world& world) {
	// Every scene: the 2D list draws textures and fonts in menus too.
	world.system<const assets::AssetKind>("ExtractAssets")
		.with<const assets::ImageData>()
		.optional() // field 1
		.with<const assets::MeshData>()
		.optional() // field 2
		.with<const assets::AnimationClips>()
		.optional() // field 3
		.with<const font::FontMetrics>()
		.optional() // field 4
		.with<const assets::AssetPath>()
		.optional() // field 5
		.with<const assets::MeshAsset>()
		.optional() // field 6
		.with<const assets::MeshParts>()
		.optional() // field 7
		.with<const assets::SurfaceInterface>()
		.optional() // field 8
		.kind(flecs::OnStore)
		.run([](flecs::iter& it) {
			profiling::Zone _zone{"RenderExtract::Assets"};
			auto& assets = it.stage().get_mut<RenderFrame>().assets;
			// The data components are Sparse, so pointers to them outlast changes to the world until the draw.
			while (it.next()) {
				const auto kinds = it.field<const assets::AssetKind>(0);
				for (const auto i : it) {
					FrameAsset asset{.id = it.entity(i).id(), .kind = kinds[i].type};
					if (it.is_set(1)) {
						const assets::ImageData& image = it.field_at<const assets::ImageData>(1, i);
						asset.version = image.version;
						asset.data = &image;
					}
					else if (it.is_set(2)) {
						const assets::MeshData& mesh = it.field_at<const assets::MeshData>(2, i);
						asset.version = mesh.version;
						asset.data = &mesh;
					}
					else if (it.is_set(3)) {
						asset.data = &it.field_at<const assets::AnimationClips>(3, i);
					}
					else if (it.is_set(4)) {
						asset.data = &it.field_at<const font::FontMetrics>(4, i);
					}
					else if (it.is_set(8)) {
						const assets::SurfaceInterface& surface = it.field_at<const assets::SurfaceInterface>(8, i);
						asset.version = surface.version;
						asset.data = &surface;
					}
					if (it.is_set(5)) {
						asset.path = &it.field_at<const assets::AssetPath>(5, i).path;
					}
					if (it.is_set(6)) {
						asset.model = &it.field_at<const assets::MeshAsset>(6, i);
					}
					if (it.is_set(7)) {
						asset.parts = &it.field_at<const assets::MeshParts>(7, i);
					}
					assets.push_back(asset);
				}
			}
		});
}

} // namespace

void RegisterRenderExtraction(const flecs::world& world) {
	world.component<RenderFrame>();
	world.set<RenderFrame>({});
	world.component<MaterialIndexCache>();
	world.set<MaterialIndexCache>({});

	// First OnStore system, in every scene: a scene without the 3D extraction systems (a menu) holds no stale draws.
	world.system("ClearRenderFrame").kind(flecs::OnStore).read<PostProcess>().run([](const flecs::iter& it) {
		auto& frame = it.stage().get_mut<RenderFrame>();
		frame.Clear();
		const auto& settings = it.stage().get<RenderSettings>();
		frame.settings.msaa_samples = MsaaSamples(settings.msaa_samples);
		frame.settings.shadow_cascades = ShadowCascades(settings.shadow_cascades);
		frame.settings.shadow_map_size = ShadowMapSize(settings.shadow_map_size);
		frame.settings.shadow_atlas_size = ShadowAtlasSize(settings.shadow_atlas_size);
		frame.settings.max_shadowed_lights = ShadowedLights(settings.max_shadowed_lights);
		frame.settings.depth_prepass = settings.depth_prepass;
		frame.settings.color_cascades = it.stage().get<ShadowDebug>().color_cascades;
		frame.settings.false_color = it.stage().get<ExposureDebug>().false_color;
		frame.settings.canvas = it.stage().get<window::Canvas>();
		if (const auto* post = it.stage().try_get<PostProcess>()) {
			frame.post_process = {
				.exposure = std::clamp(post->exposure, -kMaxExposure, kMaxExposure),
				.tone_desaturation = std::max(post->tone_desaturation, 0.0F),
				.bloom = std::clamp(post->bloom, 0.0F, 1.0F),
			};
		}
		it.stage().get_mut<MaterialIndexCache>().indices.clear();
	});

	// Every scene, so lines pushed where no view opens (a menu) don't pile up: the queue is empty after the move, with or
	// without a Renderer. Swapping keeps both vectors' capacity from Frame to Frame.
	world.system("ExtractLines").kind(flecs::OnStore).run([](const flecs::iter& it) {
		auto& queue = it.stage().get_mut<LineQueue>().lines;
		std::swap(it.stage().get_mut<RenderFrame>().lines, queue);
		queue.clear();
	});

	RegisterViewExtraction(world);
	RegisterLightExtraction(world);
	RegisterShapeExtraction<CubePrimitive>(world, "ExtractCubes", DrawShape::Cube, [](const CubePrimitive& c) {
		return ShapeExtent{.size = c.size, .radius = glm::length(c.size) * 0.5F};
	});
	RegisterShapeExtraction<SpherePrimitive>(world, "ExtractSpheres", DrawShape::Sphere, [](const SpherePrimitive& s) {
		return ShapeExtent{.size = glm::vec3(s.radius), .radius = s.radius};
	});
	RegisterShapeExtraction<QuadPrimitive>(world, "ExtractQuads", DrawShape::Quad, [](const QuadPrimitive& q) {
		return ShapeExtent{.size = {q.size.x, 0.0F, q.size.y}, .radius = glm::length(q.size) * 0.5F};
	});
	RegisterShapeExtraction<CapsulePrimitive>(
		world,
		"ExtractCapsules",
		DrawShape::Capsule,
		[](const CapsulePrimitive& c) {
			return ShapeExtent{.size = {c.radius, c.height, c.radius}, .radius = c.height * 0.5F + c.radius};
		}
	);
	RegisterMeshExtraction(world);
	RegisterAssetExtraction(world);
}

} // namespace engine::render
