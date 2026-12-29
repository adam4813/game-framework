#include "render_module.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <format>
#include <string>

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
#include "engine/level/level.hpp"
#include "engine/profiling/profiling.hpp"
#include "engine/scene/scene.hpp"
#include "engine/scripting/scripting.hpp"
#include "engine/spatial/spatial.hpp"
#include "engine/window/window.hpp"
#include "line_queue.hpp"
#include "point_light_range.hpp"
#include "render_components.hpp"
#include "render_extraction.hpp"
#include "render_settings.hpp"
#include "render_stats.hpp"
#include "renderer.hpp"
#include "shadow_debug.hpp"
#include "skeleton_posing.hpp"
#include "surface_inputs.hpp"

namespace engine::render {

using json = nlohmann::json;

flecs::entity MaterialSourceOf(const flecs::entity e) {
	if (e.has<Material>()) return e;
	const flecs::entity mat = e.target<RenderWith>();
	if (mat.is_valid()) return mat;
	// Overflow chunk entities are children of a carrier that owns the RenderWith relationship.
	const flecs::entity parent = e.parent();
	return parent.is_valid() ? parent.target<RenderWith>() : flecs::entity{};
}

namespace {

// The entity a script's surface input methods act on: the receiver's material source (MaterialSourceOf), else itself.
flecs::entity SurfaceHolder(const scripting::ScriptCallContext& ctx) {
	const flecs::entity receiver = scripting::ScriptReceiver(ctx);
	const flecs::entity holder = receiver.is_valid() ? MaterialSourceOf(receiver) : flecs::entity{};
	return holder.is_valid() ? holder : receiver;
}

// What a material sets on its surface shader, as Entity methods (surface_inputs.hpp):
//   void SetSurfaceFlag(const string &in flag, bool on)
//   void SetSurfaceParam(const string &in name, const vec4 &in value)  // as the shader reads it: a color in 0..1
//   void SetSurfaceTexture(const string &in name, const string &in path) // as Set<Role>(path) takes it; "" unbinds
void RegisterSurfaceInputScripts(const flecs::world& world) {
	using scripting::ScriptValueType;
	const auto name_param = [](const char* name) {
		return scripting::ScriptMethodParam{.type = ScriptValueType::MakeString(), .by_reference = true, .name = name};
	};
	scripting::RegisterEntityMethodForScripts(
		world,
		{.name = "SetSurfaceFlag",
		 .return_type = ScriptValueType::MakeVoid(),
		 .params = {name_param("flag"), {.type = ScriptValueType::MakeBool(), .by_reference = false, .name = "on"}}},
		[](scripting::ScriptCallContext& ctx) {
			if (const flecs::entity holder = SurfaceHolder(ctx); holder.is_valid()) {
				SetSurfaceFlag(holder, ctx.GetArgString(0), ctx.GetArgBool(1));
			}
		}
	);
	scripting::RegisterEntityMethodForScripts(
		world,
		{.name = "SetSurfaceParam",
		 .return_type = ScriptValueType::MakeVoid(),
		 .params =
			 {name_param("name"),
			  {.type = ScriptValueType::MakeObject(world.component<glm::vec4>()),
			   .by_reference = true,
			   .name = "value"}}},
		[](scripting::ScriptCallContext& ctx) {
			if (const flecs::entity holder = SurfaceHolder(ctx); holder.is_valid()) {
				SetSurfaceParam(holder, ctx.GetArgString(0), *static_cast<const glm::vec4*>(ctx.GetArgObject(1)));
			}
		}
	);
	scripting::RegisterEntityMethodForScripts(
		world,
		{.name = "SetSurfaceTexture",
		 .return_type = ScriptValueType::MakeVoid(),
		 .params = {name_param("name"), name_param("path")}},
		[](scripting::ScriptCallContext& ctx) {
			const flecs::entity holder = SurfaceHolder(ctx);
			if (!holder.is_valid()) return;
			SetSurfaceTexture(holder, ctx.GetArgString(0), assets::LoadTexture(holder.world(), ctx.GetArgString(1)));
		}
	);
}

// The Environment's image, as global functions, since a script gets no entity for a singleton:
//   string GetEnvironmentImage()                    // the image's path; "" for the gradient
//   void SetEnvironmentImage(const string &in path) // as a level writes it, or what the getter returned; "" for the gradient
void RegisterEnvironmentImageScripts(const flecs::world& world) {
	using scripting::ScriptValueType;
	scripting::RegisterGlobalFunctionForScripts(
		world,
		{.name = "GetEnvironmentImage", .return_type = ScriptValueType::MakeString(), .params = {}},
		[](scripting::ScriptCallContext& ctx, const flecs::world& w) {
			ctx.SetReturnString(assets::PathOf<EnvironmentImage>(w.entity<Environment>()));
		}
	);
	scripting::RegisterGlobalFunctionForScripts(
		world,
		{.name = "SetEnvironmentImage",
		 .return_type = ScriptValueType::MakeVoid(),
		 .params = {{.type = ScriptValueType::MakeString(), .by_reference = true, .name = "path"}}},
		[](const scripting::ScriptCallContext& ctx, const flecs::world& w) {
			std::string path = ctx.GetArgString(0);
			const bool resolved = std::filesystem::path{path}.is_absolute()
								  || path.starts_with(w.get<window::AssetRoot>().path + "/");
			if (!resolved) path = assets::ResolveAsset(w, path);
			assets::UsePath<EnvironmentImage>(w.entity<Environment>(), path);
		}
	);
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

// Level JSON's `key`: {"path": ...}, which points the material's texture role at that image.
template<typename Role>
void RegisterMapLoader(const flecs::world& world, const std::string_view key) {
	level::RegisterComponentLoader(world, key, [](const flecs::entity e, const json& j) {
		assets::UsePath<Role>(e, assets::ResolveAsset(e.world(), j.value("path", std::string{})));
	});
}

// Reads the fields a PointLight and a SpotLight share.
template<typename Light>
Light ReadPlacedLight(const json& j) {
	Light light{};
	light.color = core::JRgba(j, "color", light.color);
	light.intensity = j.value("intensity", light.intensity);
	light.constant = j.value("constant", light.constant);
	light.linear = j.value("linear", light.linear);
	light.quadratic = j.value("quadratic", light.quadratic);
	light.range = j.value("range", light.range);
	light.casts_shadows = j.value("casts_shadows", light.casts_shadows);
	return light;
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
		assets::UsePath<UseMesh>(e, assets::ResolveAsset(e.world(), j.value("path", std::string{})));
	});
	level::RegisterTag<Translucent>(world, "translucent");
	level::RegisterTag<Hidden>(world, "hidden");
	// On an Asset (a level's "assets" edit of a model's material Asset), fields left out keep the Asset's own values, the
	// file's; on an entity they take Material's defaults.
	level::RegisterComponentLoader(world, "material", [](const flecs::entity e, const json& j) {
		const bool asset = ecs::IsRegistered<assets::AssetKind>(e.world()) && e.has<assets::AssetKind>();
		Material m = asset && e.owns<Material>() ? e.get<Material>() : Material{};
		m.color = JRgba(j, "color", m.color);
		m.cast_shadow = j.value("cast_shadow", m.cast_shadow);
		m.unlit = j.value("unlit", m.unlit);
		m.double_sided = j.value("double_sided", m.double_sided);
		m.alpha_cutoff = j.value("alpha_cutoff", m.alpha_cutoff);
		m.metallic = j.value("metallic", m.metallic);
		m.roughness = j.value("roughness", m.roughness);
		m.normal_scale = j.value("normal_scale", m.normal_scale);
		m.occlusion_strength = j.value("occlusion_strength", m.occlusion_strength);
		m.emissive = JRgba(j, "emissive", m.emissive);
		m.emissive_strength = j.value("emissive_strength", m.emissive_strength);
		e.set<Material>(m);
	});
	// A level's "assets" section edits a model's material Assets, named "<file>#material/<name>" (#149 section 5).
	level::SetAssetFinder(world, [](const flecs::world& w, const std::string_view path) {
		return assets::FindPathAsset(w, assets::AssetType::Material, assets::ResolveAsset(w, path));
	});
	RegisterMapLoader<Albedo>(world, "albedo");
	RegisterMapLoader<NormalMap>(world, "normal_map");
	RegisterMapLoader<OrmMap>(world, "orm_map");
	RegisterMapLoader<EmissiveMap>(world, "emissive_map");
	level::RegisterComponentLoader(world, "shader", LoadShaderComponent);
	level::RegisterComponentLoader(world, "directional_light", [](const flecs::entity e, const json& j) {
		DirectionalLight dl{};
		dl.direction = JVec3(j, "direction", dl.direction);
		dl.color = JRgba(j, "color", dl.color);
		dl.intensity = j.value("intensity", dl.intensity);
		dl.casts_shadows = j.value("casts_shadows", dl.casts_shadows);
		dl.shadow_distance = j.value("shadow_distance", dl.shadow_distance);
		e.set<DirectionalLight>(dl);
	});

	level::RegisterComponentLoader(world, "point_light", [](const flecs::entity e, const json& j) {
		e.set<PointLight>(ReadPlacedLight<PointLight>(j));
	});

	level::RegisterComponentLoader(world, "spot_light", [](const flecs::entity e, const json& j) {
		auto sl = ReadPlacedLight<SpotLight>(j);
		sl.inner_angle = j.value("inner_angle", sl.inner_angle);
		sl.outer_angle = j.value("outer_angle", sl.outer_angle);
		e.set<SpotLight>(sl);
	});

	level::RegisterSingletonLoader(world, "environment", [](const flecs::world& w, const json& j) {
		Environment environment{};
		environment.sky = JRgba(j, "sky", environment.sky);
		environment.horizon = JRgba(j, "horizon", environment.horizon);
		environment.ground = JRgba(j, "ground", environment.ground);
		environment.intensity = j.value("intensity", environment.intensity);
		environment.rotation = j.value("rotation", environment.rotation);
		environment.draw_background = j.value("draw_background", environment.draw_background);
		w.set<Environment>(environment);
		assets::UsePath<EnvironmentImage>(
			w.entity<Environment>(),
			assets::ResolveAsset(w, j.value("image", std::string{}))
		);
	});

	level::RegisterSingletonLoader(world, "post_process", [](const flecs::world& w, const json& j) {
		PostProcess post{};
		post.exposure = j.value("exposure", post.exposure);
		post.tone_desaturation = j.value("tone_desaturation", post.tone_desaturation);
		post.bloom = j.value("bloom", post.bloom);
		w.set<PostProcess>(post);
	});

	// render_with: the parent renderable uses the freshly built (nested) child as its material entity.
	level::RegisterLink(world, "render_with", [](const flecs::entity parent, const flecs::entity child) {
		parent.add<RenderWith>(child);
	});

	// look_at: aim a camera or a spot light at another named entity — the 3D pass reads that entity's WorldTransform.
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
	world.component<LineQueue>();
	world.set<LineQueue>({});
	world.component<GpuTiming>()
		.constant("NotSupported", GpuTiming::NotSupported)
		.constant("Precise", GpuTiming::Precise)
		.constant("Coarse", GpuTiming::Coarse);
	// gpu_name (a view of the Renderer's storage) and gpu_passes (a list) stay out: the debug panels show them.
	world.component<RenderStats>()
		.member(&RenderStats::gpu_timing, "gpu_timing")
		.member(&RenderStats::gpu_software, "gpu_software")
		.member(&RenderStats::batched, "batched")
		.member(&RenderStats::culled, "culled")
		.member(&RenderStats::draw_calls, "draw_calls")
		.member(&RenderStats::instances, "instances")
		.member(&RenderStats::group_ms, "group_ms")
		.member(&RenderStats::draw_ms, "draw_ms")
		.member(&RenderStats::batched_quads, "batched_quads")
		.member(&RenderStats::batched_cubes, "batched_cubes")
		.member(&RenderStats::batched_spheres, "batched_spheres")
		.member(&RenderStats::batched_capsules, "batched_capsules")
		.member(&RenderStats::batched_meshes, "batched_meshes")
		.member(&RenderStats::lights, "lights")
		.member(&RenderStats::lights_visible, "lights_visible")
		.member(&RenderStats::lights_dropped, "lights_dropped")
		.member(&RenderStats::lights_cluster_dropped, "lights_cluster_dropped")
		.member(&RenderStats::light_cluster_ms, "light_cluster_ms")
		.member(&RenderStats::skins_posed, "skins_posed")
		.member(&RenderStats::environment_filtered, "environment_filtered")
		.member(&RenderStats::shadow_views, "shadow_views")
		.member(&RenderStats::shadow_tiles_drawn, "shadow_tiles_drawn")
		.member(&RenderStats::shadow_track_ms, "shadow_track_ms")
		.member(&RenderStats::draws_skipped, "draws_skipped");
	world.set<RenderStats>({});
	world.component<RendererRef>();
	world.set<RendererRef>({});
	world.component<DeviceLossDrill>().member<int32_t>("losses");
	world.set<DeviceLossDrill>({});
	world.component<RenderSettings>()
		.member<int32_t>("msaa_samples")
		.member<int32_t>("shadow_cascades")
		.member<int32_t>("shadow_map_size")
		.member<int32_t>("shadow_atlas_size")
		.member<int32_t>("max_shadowed_lights")
		.member<bool>("depth_prepass");
	world.set<RenderSettings>(LoadRenderSettings(world.get<window::AssetRoot>().path));

	// === Asset Roles ===
	assets::RegisterAssetRole<Albedo>(world);
	assets::RegisterAssetRole<NormalMap>(world);
	assets::RegisterAssetRole<OrmMap>(world);
	assets::RegisterAssetRole<EmissiveMap>(world);
	assets::RegisterAssetRole<EnvironmentImage>(world);
	assets::RegisterAssetRole<UseMesh>(world);
	assets::RegisterAssetRole<UseShader>(world);

	// === Reflection ===
	world.component<RenderWith>().add(flecs::Exclusive);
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
	world.component<Environment>()
		.member<core::Rgba>("sky")
		.member<core::Rgba>("horizon")
		.member<core::Rgba>("ground")
		.member<float>("intensity")
		.member<float>("rotation")
		.member<bool>("draw_background");
	world.component<PostProcess>().member<float>("exposure").member<float>("tone_desaturation").member<float>("bloom");
	world.component<ExposureDebug>().member<bool>("false_color");
	world.set<ExposureDebug>({});
	world.component<Translucent>();
	world.component<Hidden>();
	world.component<DirectionalLight>()
		.member<glm::vec3>("direction")
		.member<core::Rgba>("color")
		.member<float>("intensity")
		.member<bool>("casts_shadows")
		.member<float>("shadow_distance");
	world.component<PointLight>()
		.member<core::Rgba>("color")
		.member<float>("intensity")
		.member<float>("constant")
		.member<float>("linear")
		.member<float>("quadratic")
		.member<float>("range")
		.member<bool>("casts_shadows");
	world.component<SpotLight>()
		.member<core::Rgba>("color")
		.member<float>("intensity")
		.member<float>("constant")
		.member<float>("linear")
		.member<float>("quadratic")
		.member<float>("range")
		.member<float>("inner_angle")
		.member<float>("outer_angle")
		.member<bool>("casts_shadows");
	world.component<Material>()
		.member<core::Rgba>("color")
		.member<bool>("cast_shadow")
		.member<bool>("unlit")
		.member<bool>("double_sided")
		.member<float>("alpha_cutoff")
		.member<float>("metallic")
		.member<float>("roughness")
		.member<float>("normal_scale")
		.member<float>("occlusion_strength")
		.member<core::Rgba>("emissive")
		.member<float>("emissive_strength")
		.add<scripting::ScriptTraversal>(world.component<RenderWith>());
	world.component<SurfaceParam>().member<std::string>("name").member<glm::vec4>("value");
	ecs::RegisterVector<SurfaceParam>(world);
	if (!ecs::IsRegistered<std::vector<std::string>>(world)) {
		ecs::RegisterVector<std::string>(world);
	}
	world.component<SurfaceInputs>().member<std::vector<std::string>>("flags").member<std::vector<SurfaceParam>>(
		"params"
	);

	// === Scripting ===
	scripting::RegisterComponentForScripts(world, world.component<Camera>());
	scripting::RegisterComponentForScripts(world, world.component<CameraFollow>());
	scripting::RegisterComponentForScripts(world, world.component<CubePrimitive>());
	scripting::RegisterComponentForScripts(world, world.component<SpherePrimitive>());
	scripting::RegisterComponentForScripts(world, world.component<QuadPrimitive>());
	scripting::RegisterComponentForScripts(world, world.component<CapsulePrimitive>());
	scripting::RegisterComponentForScripts(world, world.component<DirectionalLight>());
	scripting::RegisterComponentForScripts(world, world.component<PointLight>());
	scripting::RegisterComponentForScripts(world, world.component<SpotLight>());
	scripting::RegisterComponentForScripts(world, world.component<Material>());
	scripting::RegisterComponentForScripts(world, world.component<SpriteAtlas>());
	scripting::RegisterSingletonForScripts(
		world,
		world.component<Environment>(),
		scripting::SingletonAccess::ReadWrite
	);
	scripting::RegisterSingletonForScripts(
		world,
		world.component<PostProcess>(),
		scripting::SingletonAccess::ReadWrite
	);
	RegisterEnvironmentImageScripts(world);

	// === Asset Roles on Entity: string Get<name>() and Set<name>(path or Asset) ===
	// A material's roles act on the entity the renderer draws the material from (MaterialSourceOf).
	scripting::RegisterAssetRoleForScripts<Albedo, MaterialSourceOf>(world, "Albedo");
	scripting::RegisterAssetRoleForScripts<NormalMap, MaterialSourceOf>(world, "NormalMap");
	scripting::RegisterAssetRoleForScripts<OrmMap, MaterialSourceOf>(world, "OrmMap");
	scripting::RegisterAssetRoleForScripts<EmissiveMap, MaterialSourceOf>(world, "EmissiveMap");
	scripting::RegisterAssetRoleForScripts<UseShader, MaterialSourceOf>(world, "SurfaceShader");
	RegisterSurfaceInputScripts(world);
	scripting::RegisterAssetRoleForScripts<UseMesh>(world, "Mesh");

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

	// === Script global: SetHidden(Entity, bool hidden) ===
	// Adds or removes the Hidden tag, which hides the entity and its subtree (see Hidden).
	const auto entity_type = scripting::ScriptValueType::MakeObject(world.component<scripting::ScriptEntityRef>());
	scripting::RegisterGlobalFunctionForScripts(
		world,
		scripting::ScriptMethodSignature{
			.name = "SetHidden",
			.return_type = scripting::ScriptValueType::MakeVoid(),
			.params =
				{{.type = entity_type, .by_reference = false, .name = "entity"},
				 {.type = scripting::ScriptValueType::MakeBool(), .by_reference = false, .name = "hidden"}},
		},
		[](const scripting::ScriptCallContext& ctx, const flecs::world&) {
			const flecs::entity e = scripting::ScriptEntityArg(ctx, 0);
			if (!e.is_valid()) return;
			if (ctx.GetArgBool(1)) {
				e.add<Hidden>();
			}
			else {
				e.remove<Hidden>();
			}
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
			// Keep a material the level authored (an atlas's "material" loads before its "sprite_atlas").
			if (!e.has<Material>()) {
				e.set<Material>({.color = {.r = 255, .g = 255, .b = 255, .a = 255}});
			}
			assets::UsePath<Albedo>(e, sa.texture_path);
		});

	world.observer<>("LinkSpriteAtlasToRenderWith")
		.event(flecs::OnAdd)
		.with<UseSpriteAtlas>(flecs::Wildcard)
		.each([](const flecs::entity e) {
			if (e.has<RenderWith>(flecs::Wildcard)) return;
			e.add<RenderWith>(e.target<UseSpriteAtlas>());
		});

	// What a level authors on the world ends with its scene, or the next scene would inherit it.
	world.observer<scene::Active>("ResetLevelLook")
		.event(flecs::OnRemove)
		.with<scene::SceneComponent>()
		.each([](const flecs::iter& it, size_t, scene::Active) {
			it.stage().remove<Environment>();
			it.stage().entity<Environment>().remove<EnvironmentImage>(flecs::Wildcard);
			it.stage().remove<PostProcess>();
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

	// Skinned models posed on the CPU once per Frame, after AdvanceAnimation, for extraction to copy.
	RegisterSkeletonPosing(world);

	// The RenderFrame and its extraction (ADR 0010): the frame's clear is the first OnStore system.
	RegisterRenderExtraction(world);
	RegisterShadowDebug(world);

	// === SYSTEM: the device-loss drill ===
	// Not Pausable and in every scene: recovery is tried in whatever the game shows. OnStore, so the loss lands before
	// this Frame's Render, which recovers.
	std::ignore = world.system("RunDeviceLossDrill").kind(flecs::OnStore).run([](const flecs::iter& it) {
		auto& drill = it.stage().get_mut<DeviceLossDrill>();
		Renderer* renderer = it.stage().get<RendererRef>().ptr;
		if (drill.losses <= 0 || renderer == nullptr) {
			return;
		}
		if (renderer->ForceDeviceLoss()) {
			--drill.losses;
		}
	});

	// === Emit render pipeline metrics ===
	// Runs PostFrame. The values are the RenderStats App copied from the Renderer after the last Frame's Render, and
	// the window's FrameClock, so this adds zero compute cost to the hot path. RegisterStatsEmitter owns
	// the ProfileStats entity + plumbing; ProfilerModule flushes it each frame.
	std::ignore =
		profiling::RegisterStatsEmitter(
			world,
			"RenderStatsPlot",
			[](const flecs::world& w, profiling::ProfileStats& stats) {
				const auto& rs = w.get<RenderStats>();
				const auto& clock = w.get<window::FrameClock>();

				// FPS and frame time — the top-level frame budget indicators.
				stats.Plot("RenderModule", "render.fps", static_cast<int64_t>(clock.fps));
				stats.Plot("RenderModule", "render.frame_ms", static_cast<double>(clock.dt * 1000.0f));

				// Per-type counts of what the opaque batch drew.
				stats.Plot("RenderModule", "render.batched.total", static_cast<int64_t>(rs.batched));
				stats.Plot("RenderModule", "render.batched.quads", static_cast<int64_t>(rs.batched_quads));
				stats.Plot("RenderModule", "render.batched.cubes", static_cast<int64_t>(rs.batched_cubes));
				stats.Plot("RenderModule", "render.batched.spheres", static_cast<int64_t>(rs.batched_spheres));
				stats.Plot("RenderModule", "render.batched.capsules", static_cast<int64_t>(rs.batched_capsules));
				stats.Plot("RenderModule", "render.batched.meshes", static_cast<int64_t>(rs.batched_meshes));
				stats.Plot("RenderModule", "render.culled", static_cast<int64_t>(rs.culled));
				stats.Plot("RenderModule", "render.skins_posed", static_cast<int64_t>(rs.skins_posed));
				stats.Plot("RenderModule", "render.shadow_tiles_drawn", static_cast<int64_t>(rs.shadow_tiles_drawn));
				stats.Plot("RenderModule", "render.shadow_track_ms", rs.shadow_track_ms);
				stats.Plot("RenderModule", "render.environment_filtered", int64_t{rs.environment_filtered});

				// CPU timing breakdown of the batch: group, then draw.
				stats.Plot("RenderModule", "render.group_ms", rs.group_ms);
				stats.Plot("RenderModule", "render.draw_ms", rs.draw_ms);

				// Point and spot lights: what the scene holds, what the frame evaluates, and what it costs to cluster them.
				stats.Plot("RenderModule", "render.lights.total", static_cast<int64_t>(rs.lights));
				stats.Plot("RenderModule", "render.lights.visible", static_cast<int64_t>(rs.lights_visible));
				stats.Plot("RenderModule", "render.lights.dropped", static_cast<int64_t>(rs.lights_dropped));
				stats.Plot(
					"RenderModule",
					"render.lights.cluster_dropped",
					static_cast<int64_t>(rs.lights_cluster_dropped)
				);
				stats.Plot("RenderModule", "render.lights.cluster_ms", rs.light_cluster_ms);

				// Draw calls and instance count.
				stats.Plot("RenderModule", "render.draw_calls", static_cast<int64_t>(rs.draw_calls));
				stats.Plot("RenderModule", "render.instances", static_cast<int64_t>(rs.instances));

				// GPU time per pass, from the Frame whose timestamps came back during the last Render (up to 3 Frames
				// late). A Frame with none plots nothing.
				for (const auto& [pass, ms] : rs.gpu_passes) {
					stats.Plot("RenderModule", std::format("gpu/{}", pass), ms);
				}
			}
		).add<scene::GameScene>();

	ecs::Log(world).info("[RenderModule] Registered render systems with Flecs");
}

} // namespace engine::render
