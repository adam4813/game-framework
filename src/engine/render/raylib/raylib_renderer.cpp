#include "raylib_renderer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <raylib.h>
#include <raymath.h>
#include <rlgl.h>
#include <spdlog/spdlog.h>

#include "engine/assets/assets_components.hpp"
#include "engine/font/font_components.hpp"
#include "engine/platform/gltf_materials.hpp"
#include "engine/platform/raylib/raylib_canvas.hpp"
#include "engine/platform/raylib/rl_imgui.hpp"
#include "engine/platform/shader_source.hpp"
#include "engine/profiling/profiling.hpp"
#include "engine/render/frustum.hpp"
#include "engine/render/light_clusters.hpp"

namespace engine::render {

namespace {

using core::Rect;
using core::Rgba;

// The GPU resources behind the Renderer's Asset caches, indexed by handle. A freed slot is emptied, never reused.
// File-scope because raylib has one GL context: one RaylibRenderer per process.

// Loaded models (mesh Assets with a file).
std::vector<Model> g_models;
// Per model handle, the glTF doubleSided flag of each raylib material (index 0 is raylib's default material, always
// false; index i + 1 is glTF material i). Empty for a model that isn't glTF.
std::vector<std::vector<bool>> g_model_double_sided;
// Skeletal animation sets (all clips of one model file).
// raylib resamples every clip to a fixed 17 ms frame step. Clip names and durations come from the animation-set Asset
// (read with cgltf), not from here.
struct SkeletalSet {
	ModelAnimation* clips = nullptr;
	int count = 0;
};
constexpr int kMaxSkinningBones = 64; // keep in sync with MAX_BONES in lit_skinned.vs
std::vector<SkeletalSet> g_skeletal_sets;

// Runtime meshes (mesh Assets made with CreateMesh); a freed slot keeps vertexCount 0.
std::vector<Mesh> g_dynamic_meshes;

// Fonts; a freed slot keeps texture id 0.
std::vector<Font> g_fonts;

// The font at `handle`, or nullptr for -1, an unknown handle or a freed one.
const Font* LoadedFont(const int handle) {
	if (handle < 0 || static_cast<size_t>(handle) >= g_fonts.size() || g_fonts[handle].texture.id == 0) {
		return nullptr;
	}
	return &g_fonts[handle];
}

// Textures uploaded from image Assets; a freed slot keeps id 0.
std::vector<Texture2D> g_textures;

// What every shader file is prefixed with, so one source serves both GL dialects (LoadShaderSource).
#if defined(__EMSCRIPTEN__)
constexpr auto kGlslHeader =
	"#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\n";
#else
constexpr auto kGlslHeader = "#version 330\n";
#endif

std::string ShaderPath(const std::string_view file) {
#if defined(__EMSCRIPTEN__)
	const std::string dir = "/assets/shaders";
#else
	const std::string dir = std::string(GetApplicationDirectory()) + "assets/shaders";
#endif
	return file.empty() ? dir : dir + "/" + std::string(file);
}

// Loads a program from shader files; an empty path uses raylib's default stage. Returns nothing, having logged why, when
// a file can't be read or the program doesn't compile.
std::optional<Shader> LoadProgram(const std::string& vs_path, const std::string& fs_path) {
	std::string sources[2];
	const std::string* paths[2] = {&vs_path, &fs_path};
	for (int i = 0; i < 2; ++i) {
		if (paths[i]->empty()) continue;
		auto source = platform::LoadShaderSource(*paths[i], kGlslHeader);
		if (!source) {
			spdlog::warn("[RaylibRenderer] {}", source.error());
			return std::nullopt;
		}
		sources[i] = *std::move(source);
	}
	const Shader shader = LoadShaderFromMemory(
		vs_path.empty() ? nullptr : sources[0].c_str(),
		fs_path.empty() ? nullptr : sources[1].c_str()
	);
	if (shader.id == rlGetShaderIdDefault()) {
		spdlog::warn("[RaylibRenderer] Shader failed to compile (vs={}, fs={})", vs_path, fs_path);
		return std::nullopt;
	}
	return shader;
}

// The clustered lights' textures keep fixed units above the ones raylib binds material maps to (0 to 11).
constexpr int kLightTextureUnit = 12;
constexpr int kClusterTextureUnit = 13;
constexpr int kLightIndexTextureUnit = 14;

// A color as the shaders take it, with its intensity in w.
glm::vec4 ToShaderColor(const Rgba& c, const float w) {
	return {static_cast<float>(c.r) / 255.0f, static_cast<float>(c.g) / 255.0f, static_cast<float>(c.b) / 255.0f, w};
}

// One program's uniforms from lighting.glsl. A uniform the program doesn't use stays at -1 and is skipped.
struct LightingLocs {
	int light_dir = -1;
	int light_color = -1;
	int ambient = -1;
	int view_pos = -1;
	int view_forward = -1;
	int specular = -1;
	int shininess = -1;
	int point_light_count = -1;
	int cluster_grid = -1;
	int cluster_tile = -1;
	int cluster_slice = -1;

	// Looks the uniforms up and points the program's light samplers at their texture units.
	void Resolve(const Shader& shader) {
		light_dir = GetShaderLocation(shader, "lightDir");
		light_color = GetShaderLocation(shader, "lightColor");
		ambient = GetShaderLocation(shader, "ambient");
		view_pos = GetShaderLocation(shader, "viewPos");
		view_forward = GetShaderLocation(shader, "viewForward");
		specular = GetShaderLocation(shader, "specularStrength");
		shininess = GetShaderLocation(shader, "shininess");
		point_light_count = GetShaderLocation(shader, "pointLightCount");
		cluster_grid = GetShaderLocation(shader, "clusterGrid");
		cluster_tile = GetShaderLocation(shader, "clusterTile");
		cluster_slice = GetShaderLocation(shader, "clusterSlice");
		const auto bind_sampler = [&](const char* name, const int unit) {
			SetShaderValue(shader, GetShaderLocation(shader, name), &unit, SHADER_UNIFORM_INT);
		};
		bind_sampler("lightTexture", kLightTextureUnit);
		bind_sampler("clusterTexture", kClusterTextureUnit);
		bind_sampler("lightIndexTexture", kLightIndexTextureUnit);
	}

	void UploadCamera(const Shader& shader, const glm::vec3 position, const glm::vec3 forward) const {
		SetShaderValue(shader, view_pos, glm::value_ptr(position), SHADER_UNIFORM_VEC3);
		SetShaderValue(shader, view_forward, glm::value_ptr(forward), SHADER_UNIFORM_VEC3);
	}

	// The directional light `sun`, the ambient light and the clustered point lights' grid.
	void Upload(
		const Shader& shader,
		const RenderLight& sun,
		const RenderEnvironment& environment,
		const int visible_lights
	) const {
		const glm::vec3 dir = glm::normalize(sun.direction);
		const glm::vec4 color = ToShaderColor(sun.color, sun.intensity);
		const glm::vec4 ambient_color = ToShaderColor(environment.ambient_color, environment.ambient_intensity);
		SetShaderValue(shader, light_dir, glm::value_ptr(dir), SHADER_UNIFORM_VEC3);
		SetShaderValue(shader, light_color, glm::value_ptr(color), SHADER_UNIFORM_VEC4);
		SetShaderValue(shader, ambient, glm::value_ptr(ambient_color), SHADER_UNIFORM_VEC4);
		SetShaderValue(shader, specular, &sun.specular_strength, SHADER_UNIFORM_FLOAT);
		SetShaderValue(shader, shininess, &sun.shininess, SHADER_UNIFORM_FLOAT);

		const int grid[3] = {kClusterTilesX, kClusterTilesY, kClusterSlices};
		const float tile[2] = {
			static_cast<float>(kClusterTilesX) / static_cast<float>(platform::RaylibCanvas().texture.width),
			static_cast<float>(kClusterTilesY) / static_cast<float>(platform::RaylibCanvas().texture.height),
		};
		const auto [scale, bias] = SliceMapping();
		const float slice[2] = {scale, bias};
		SetShaderValue(shader, point_light_count, &visible_lights, SHADER_UNIFORM_INT);
		SetShaderValue(shader, cluster_grid, grid, SHADER_UNIFORM_IVEC3);
		SetShaderValue(shader, cluster_tile, tile, SHADER_UNIFORM_VEC2);
		SetShaderValue(shader, cluster_slice, slice, SHADER_UNIFORM_VEC2);
	}
};

// Lit-rendering resources: the Phong shader, its custom uniform locations, the shared material,
// cached unit primitive meshes, and the per-frame lighting/shadow state. Built by the RaylibRenderer's
// constructor and torn down by its destructor.
struct LitState {
	bool ready = false;
	Shader shader{};
	::Material material{}; // shared material; diffuse colour/texture swapped per draw
	Texture2D white{};     // 1x1 white fallback so untextured primitives stay flat-coloured

	Mesh cube{};
	Mesh sphere{};   // unit radius
	Mesh plane{};    // 1x1 on the XZ plane, +Y normal
	Mesh cylinder{}; // unit radius, unit height, base at y=0

	// Custom uniform locations (matModel/matNormal/mvp/colDiffuse/texture0 are bound by raylib).
	LightingLocs lighting;
	int loc_shadow_pass = -1;
	int loc_shadow_color = -1;
	int loc_unlit = -1;
	int loc_alpha_cutoff = -1;

	bool shadows_enabled = false;
	glm::mat4 shadow_matrix{1.0f};
};

LitState g_lit;
// The skinned variant of the lit program (lit_skinned.vs + lit.fs). Same uniforms and draw path as g_lit, fed by
// the same lighting; only the vertex stage differs. `ready` stays false when it fails to load.
LitState g_skin;

// Instanced-rendering resources: a variant of the lit shader whose vertex stage reads the model
// matrix and colour from per-instance vertex attributes, so many copies of one primitive draw in a
// single call. Built alongside g_lit. Raw GL/raylib resource handles; another Renderer batches with
// its own machinery.
struct InstancedState {
	bool ready = false;
	Shader shader{};

	// Custom vertex-attribute locations for the per-instance data (queried after link).
	int attr_transform = -1; // "instanceTransform" (mat4 → occupies attr_transform .. +3)
	int attr_color = -1;     // "instanceColor" (vec4)

	// Uniform locations. mvp/colDiffuse/texture0 are bound by raylib; the rest match lit.fs/vs.
	int loc_mvp = -1;
	int loc_col_diffuse = -1;
	LightingLocs lighting;
	int loc_shadow_pass = -1;
	int loc_shadow_color = -1;
	int loc_shadow_matrix = -1;
	int loc_unlit = -1;
	int loc_alpha_cutoff = -1;
};

InstancedState g_inst;

// A mesh that can be GPU-instanced: its geometry plus persistent per-instance VBOs (transform + colour) attached to
// the mesh VAO, grown on demand.
struct RenderMesh {
	Mesh mesh{};
	unsigned int transform_vbo = 0;
	unsigned int color_vbo = 0;
	int instance_capacity = 0;
};

// The built-in unit primitives, registered at init; they own their geometry. RenderCommand::mesh indexes this vector.
std::vector<RenderMesh> g_render_meshes;

// Per model handle, one RenderMesh per sub-mesh, built on the model's first instanced draw (empty until then). Each is
// a copy of the model's Mesh that borrows its geometry but has a VAO of its own: the instance attributes would
// otherwise overwrite attribute slots (vertex colors, tangents, bones) the model's direct and skinned draws read.
std::vector<std::vector<RenderMesh>> g_model_parts;

// The clustered point lights on the GPU, in the layout lighting.glsl reads, and the frame's lists they're filled from.
struct LightClusterState {
	unsigned int light_texture = 0;
	unsigned int cluster_texture = 0;
	unsigned int index_texture = 0;
	LightClusters clusters;
	std::vector<float> texels; // staging buffer, reused across uploads
};

LightClusterState g_light_clusters;

Texture2D ResolveTextureHandle(const int texture, const Texture2D& fallback) {
	return (texture >= 0 && texture < static_cast<int>(g_textures.size())) ? g_textures[static_cast<size_t>(texture)]
																		   : fallback;
}

// glm is column-major; map column i to raylib Matrix column i (raylib is also column-major).
Matrix ToRayMatrix(const glm::mat4& m) {
	Matrix r;
	r.m0 = m[0][0];
	r.m1 = m[0][1];
	r.m2 = m[0][2];
	r.m3 = m[0][3];
	r.m4 = m[1][0];
	r.m5 = m[1][1];
	r.m6 = m[1][2];
	r.m7 = m[1][3];
	r.m8 = m[2][0];
	r.m9 = m[2][1];
	r.m10 = m[2][2];
	r.m11 = m[2][3];
	r.m12 = m[3][0];
	r.m13 = m[3][1];
	r.m14 = m[3][2];
	r.m15 = m[3][3];
	return r;
}

// Sets raylib's raster state for the draws inside its scope: wire mode, and back-face culling off for a double-sided
// material. It restores the defaults (filled, back faces culled) when it leaves scope. rlgl queues immediate-mode
// geometry, so it flushes on each change to bracket exactly the geometry drawn inside. With neither flag set it does
// nothing, so the default draw path pays nothing.
//
// Pass `Flush::No` around a raw rlgl draw that has bound its own shader (the instanced path): nothing is queued
// there, and a flush draws through the default shader and leaves no program bound.
class RasterScope {
public:
	enum class Flush : uint8_t { Yes, No };

	RasterScope(const bool wireframe, const bool double_sided, const Flush flush = Flush::Yes) :
			wireframe(wireframe), doubleSided(double_sided), flush(flush == Flush::Yes) {
		if (!wireframe && !double_sided) {
			return;
		}
		if (this->flush) {
			rlDrawRenderBatchActive();
		}
		if (wireframe) {
			rlEnableWireMode();
		}
		if (double_sided) {
			rlDisableBackfaceCulling();
		}
	}
	~RasterScope() {
		if (!wireframe && !doubleSided) {
			return;
		}
		if (flush) {
			rlDrawRenderBatchActive();
		}
		if (wireframe) {
			rlDisableWireMode();
		}
		if (doubleSided) {
			rlEnableBackfaceCulling();
		}
	}
	RasterScope(const RasterScope&) = delete;
	RasterScope& operator=(const RasterScope&) = delete;

private:
	bool wireframe;
	bool doubleSided;
	bool flush;
};

// Turns depth writes off for the draws inside its scope when `material.depth_write` is false (the translucent pass):
// they still test depth but leave it untouched, so a blended surface neither hides what draws after it nor disturbs
// the opaque depth. It flushes rlgl's queued geometry on entry and exit so the toggle brackets exactly these draws.
// With depth writes on it does nothing.
class DepthWriteScope {
public:
	explicit DepthWriteScope(const DrawMaterial& material) : off(!material.depth_write) {
		if (!off) {
			return;
		}
		rlDrawRenderBatchActive();
		rlDisableDepthMask();
	}
	~DepthWriteScope() {
		if (!off) {
			return;
		}
		rlDrawRenderBatchActive();
		rlEnableDepthMask();
	}
	DepthWriteScope(const DepthWriteScope&) = delete;
	DepthWriteScope& operator=(const DepthWriteScope&) = delete;

private:
	bool off;
};

void DrawMeshWithMaterial(
	const Mesh& mesh,
	const ::Material& material,
	const glm::mat4& model,
	const bool wireframe,
	const bool double_sided
) {
	const RasterScope raster{wireframe, double_sided};
	::DrawMesh(mesh, material, ToRayMatrix(model));
}

// Projects world-space geometry onto the plane y = ground along the light direction `l`.
glm::mat4 BuildShadowMatrix(const glm::vec3& l, const float ground) {
	glm::mat4 s{1.0f};
	const float k = 1.0f / l.y;
	s[1][0] = -l.x * k;
	s[1][1] = 0.0f;
	s[1][2] = -l.z * k;
	s[3][0] = l.x * k * ground;
	s[3][1] = ground;
	s[3][2] = l.z * k * ground;
	return s;
}

Color ToRay(const Rgba& c) { return Color{.r = c.r, .g = c.g, .b = c.b, .a = c.a}; }

Rectangle ToRay(const Rect& r) { return Rectangle{.x = r.x, .y = r.y, .width = r.w, .height = r.h}; }

Vector2 ToRay(const glm::vec2& v) { return Vector2{.x = v.x, .y = v.y}; }

Vector3 ToRay(const glm::vec3& v) { return Vector3{.x = v.x, .y = v.y, .z = v.z}; }

// Loads one lit program (vertex stage `vs` + fragment stage `fs`) into `lit`: the shader, its lighting uniform
// locations, the white fallback texture and the shared material. Returns false, leaving `lit` unchanged, when the
// shader fails to compile.
bool LoadLitProgram(LitState& lit, const std::string& vs, const std::string& fs) {
	const auto shader = LoadProgram(vs, fs);
	if (!shader) return false;
	lit.shader = *shader;

	// raylib binds matModel/matNormal/mvp/colDiffuse/texture0 automatically by name; resolve the
	// custom uniforms here.
	lit.lighting.Resolve(lit.shader);
	lit.loc_shadow_pass = GetShaderLocation(lit.shader, "shadowPass");
	lit.loc_unlit = GetShaderLocation(lit.shader, "unlit");
	lit.loc_alpha_cutoff = GetShaderLocation(lit.shader, "alphaCutoff");
	lit.loc_shadow_color = GetShaderLocation(lit.shader, "shadowColor");

	const Image white_img = GenImageColor(1, 1, WHITE);
	lit.white = LoadTextureFromImage(white_img);
	UnloadImage(white_img);

	lit.material = LoadMaterialDefault();
	lit.material.shader = lit.shader;
	lit.material.maps[MATERIAL_MAP_DIFFUSE].texture = lit.white;
	return true;
}

// Builds the Phong shader, cached primitive meshes, shared material, and white fallback texture.
// Safe to call once GL is initialised; a shader load failure leaves g_lit.ready false so the
// draw paths fall back to unlit immediate-mode rendering.
void InitLitResources() {
	if (g_lit.ready) return;

	const std::string vs = ShaderPath("lit.vs");
	const std::string fs = ShaderPath("lit.fs");

	if (!LoadLitProgram(g_lit, vs, fs)) {
		TraceLog(LOG_WARNING, "[RaylibRenderer] Lit shader failed to load; falling back to unlit rendering");
		return;
	}

	g_lit.cube = GenMeshCube(1.0f, 1.0f, 1.0f);
	g_lit.sphere = GenMeshSphere(1.0f, 24, 24);
	g_lit.plane = GenMeshPlane(1.0f, 1.0f, 1, 1);
	g_lit.cylinder = GenMeshCylinder(1.0f, 1.0f, 24);

	g_lit.ready = true;

	// The skinned program is optional: without it, skinned models draw in their bind pose.
	const std::string skin_vs = ShaderPath("lit_skinned.vs");
	if (LoadLitProgram(g_skin, skin_vs, fs)) {
		g_skin.shader.locs[SHADER_LOC_BONE_MATRICES] = GetShaderLocation(g_skin.shader, "boneMatrices");
		g_skin.material.shader = g_skin.shader; // material holds a copy of the shader struct; refresh its locs
		g_skin.ready = true;
	}
	else {
		TraceLog(LOG_WARNING, "[RaylibRenderer] Skinned lit shader failed to load; skinned models draw in bind pose");
	}
}

void ShutdownLitResources() {
	if (!g_lit.ready) return;
	UnloadMesh(g_lit.cube);
	UnloadMesh(g_lit.sphere);
	UnloadMesh(g_lit.plane);
	UnloadMesh(g_lit.cylinder);
	UnloadTexture(g_lit.white);
	// Material shares g_lit.shader; unload the shader once and clear the material's copy so
	// UnloadMaterial doesn't double-free it (the default map textures are shared, too).
	UnloadShader(g_lit.shader);
	g_lit = LitState{};
	if (g_skin.shader.id != 0) {
		UnloadTexture(g_skin.white);
		UnloadShader(g_skin.shader);
	}
	g_skin = LitState{};
}

// The diffuse texture a model's mesh `i` was authored with, or the white texture when it has none.
Texture2D MeshFallbackTexture(const Model& model, const int i) {
	if (model.meshMaterial != nullptr
		&& model.materials != nullptr
		&& model.materialCount > 0
		&& model.meshMaterial[i] >= 0
		&& model.meshMaterial[i] < model.materialCount) {
		const Texture2D source = model.materials[model.meshMaterial[i]].maps[MATERIAL_MAP_DIFFUSE].texture;
		if (source.id != 0) {
			return source;
		}
	}
	return g_lit.white;
}

// `material` with its tint multiplied by the base color model mesh `i` was authored with (a glTF
// baseColorFactor), so an untextured model keeps its own colors under the entity's tint. White (the
// default Material color) leaves the authored colors untouched.
DrawMaterial WithAuthoredColor(const DrawMaterial& material, const Model& model, const int i) {
	DrawMaterial result = material;
	if (model.meshMaterial == nullptr
		|| model.materials == nullptr
		|| model.meshMaterial[i] < 0
		|| model.meshMaterial[i] >= model.materialCount) {
		return result;
	}
	const Color authored = model.materials[model.meshMaterial[i]].maps[MATERIAL_MAP_DIFFUSE].color;
	const auto modulate = [](const uint8_t tint, const uint8_t base) {
		return static_cast<uint8_t>(static_cast<int>(tint) * static_cast<int>(base) / 255);
	};
	result.tint = {
		.r = modulate(material.tint.r, authored.r),
		.g = modulate(material.tint.g, authored.g),
		.b = modulate(material.tint.b, authored.b),
		.a = modulate(material.tint.a, authored.a),
	};
	return result;
}

// `material` for mesh `i` of loaded model `handle`, made double-sided when that mesh's glTF material is.
DrawMaterial WithMeshDoubleSided(const DrawMaterial& material, const int handle, const Model& model, const int i) {
	DrawMaterial result = material;
	if (model.meshMaterial == nullptr) {
		return result;
	}
	const std::vector<bool>& flags = g_model_double_sided[static_cast<size_t>(handle)];
	const int index = model.meshMaterial[i];
	if (index >= 0 && index < static_cast<int>(flags.size()) && flags[static_cast<size_t>(index)]) {
		result.double_sided = true;
	}
	return result;
}

// Draws a cached mesh with the lit material, then an optional planar projected shadow.
void DrawLitMeshWithFallbackTexture(
	LitState& lit,
	const Mesh& mesh,
	const glm::mat4& model,
	const DrawMaterial& material,
	const Texture2D& fallback_texture
) {
	const Rgba color = material.tint;
	const int texture = material.texture;
	const bool cast_shadow = material.cast_shadow;
	const bool wireframe = material.wireframe;

	lit.material.maps[MATERIAL_MAP_DIFFUSE].color = ToRay(color);
	lit.material.maps[MATERIAL_MAP_DIFFUSE].texture = ResolveTextureHandle(texture, fallback_texture);

	constexpr float kOff = 0.0f;
	constexpr float kOn = 1.0f;
	SetShaderValue(lit.shader, lit.loc_shadow_pass, &kOff, SHADER_UNIFORM_FLOAT);
	// Wire edges carry the faces' normals, so lighting them leaves the edges on a lit scene's dark side near black
	// and unreadable. Draw them at the flat tint instead.
	const float unlit = (material.unlit || wireframe) ? kOn : kOff;
	SetShaderValue(lit.shader, lit.loc_unlit, &unlit, SHADER_UNIFORM_FLOAT);
	SetShaderValue(lit.shader, lit.loc_alpha_cutoff, &material.alpha_cutoff, SHADER_UNIFORM_FLOAT);

	if (wireframe) {
		DrawMeshWithMaterial(mesh, lit.material, model, true, material.double_sided);
		return;
	}

	DrawMeshWithMaterial(mesh, lit.material, model, false, material.double_sided);

	if (cast_shadow && lit.shadows_enabled) {
		const glm::mat4 shadow_model = lit.shadow_matrix * model;
		SetShaderValue(lit.shader, lit.loc_shadow_pass, &kOn, SHADER_UNIFORM_FLOAT);
		rlDisableDepthMask(); // shadows blend without fighting the receiver's depth
		// Culled even for a double-sided material: the flattened shadow needs no back faces, and both would double-blend.
		DrawMeshWithMaterial(mesh, lit.material, shadow_model, false, false);
		if (material.depth_write) {
			rlEnableDepthMask(); // a translucent draw's DepthWriteScope restores it instead, after its last mesh
		}
		SetShaderValue(lit.shader, lit.loc_shadow_pass, &kOff, SHADER_UNIFORM_FLOAT);
	}
}

void DrawLitMesh(const Mesh& mesh, const glm::mat4& model, const DrawMaterial& material) {
	DrawLitMeshWithFallbackTexture(g_lit, mesh, model, material, g_lit.white);
}

// Builds the instanced lit shader and registers the built-in unit primitive meshes used for
// GPU-instanced batching. Call after InitLitResources; on shader-load failure g_inst.ready stays
// false and the batch falls back to per-item draws.
void InitInstancedResources() {
	if (g_inst.ready) return;

	const auto shader = LoadProgram(ShaderPath("lit_inst.vs"), ShaderPath("lit.fs"));
	if (!shader) {
		TraceLog(LOG_WARNING, "[RaylibRenderer] Instanced shader failed to load; batching uses per-item draws");
		return;
	}
	g_inst.shader = *shader;

	// Per-instance attribute locations are assigned by the linker; query them by name.
	g_inst.attr_transform = GetShaderLocationAttrib(g_inst.shader, "instanceTransform");
	g_inst.attr_color = GetShaderLocationAttrib(g_inst.shader, "instanceColor");
	// raylib auto-binds mvp/colDiffuse/texture0 into shader.locs; the rest are custom uniforms.
	g_inst.loc_mvp = g_inst.shader.locs[SHADER_LOC_MATRIX_MVP];
	g_inst.loc_col_diffuse = g_inst.shader.locs[SHADER_LOC_COLOR_DIFFUSE];
	g_inst.lighting.Resolve(g_inst.shader);
	g_inst.loc_shadow_pass = GetShaderLocation(g_inst.shader, "shadowPass");
	g_inst.loc_unlit = GetShaderLocation(g_inst.shader, "unlit");
	g_inst.loc_alpha_cutoff = GetShaderLocation(g_inst.shader, "alphaCutoff");
	g_inst.loc_shadow_color = GetShaderLocation(g_inst.shader, "shadowColor");
	g_inst.loc_shadow_matrix = GetShaderLocation(g_inst.shader, "shadowMatrix");

	if (g_inst.attr_transform < 0 || g_inst.attr_color < 0) {
		TraceLog(LOG_WARNING, "[RaylibRenderer] Instanced shader missing per-instance attributes; batching disabled");
		UnloadShader(g_inst.shader);
		g_inst = InstancedState{};
		return;
	}

	// Register the built-in primitives, in kCubeMesh .. kCylinderMesh order. These meshes are dedicated
	// to instancing so their VAO instance-attribute state never affects the per-item path.
	g_render_meshes.clear();
	g_render_meshes.push_back({.mesh = GenMeshCube(1.0f, 1.0f, 1.0f)});   // kCubeMesh
	g_render_meshes.push_back({.mesh = GenMeshSphere(1.0f, 24, 24)});     // kSphereMesh
	g_render_meshes.push_back({.mesh = GenMeshPlane(1.0f, 1.0f, 1, 1)});  // kPlaneMesh
	g_render_meshes.push_back({.mesh = GenMeshCylinder(1.0f, 1.0f, 24)}); // kCylinderMesh

	g_inst.ready = true;
}

void UnloadInstanceBuffers(const RenderMesh& rm) {
	if (rm.transform_vbo != 0) rlUnloadVertexBuffer(rm.transform_vbo);
	if (rm.color_vbo != 0) rlUnloadVertexBuffer(rm.color_vbo);
}

// Frees what a model's parts own (their VAOs and per-instance buffers); the geometry belongs to the model.
void UnloadModelParts(std::vector<RenderMesh>& parts) {
	for (const RenderMesh& rm : parts) {
		UnloadInstanceBuffers(rm);
		rlUnloadVertexArray(rm.mesh.vaoId);
	}
	parts.clear();
}

// Gives `part` a VAO of its own over the geometry of `mesh`, with the attributes lit_inst.vs reads. False when the
// GPU has no VAOs.
bool BuildModelPart(const Mesh& mesh, RenderMesh& part) {
	const unsigned int vao = rlLoadVertexArray();
	if (vao == 0) return false;

	const auto attach = [&](const unsigned int location, const int components, const int type, const bool normalized) {
		if (mesh.vboId[location] == 0) return;
		rlEnableVertexBuffer(mesh.vboId[location]);
		rlSetVertexAttribute(location, components, type, normalized, 0, 0);
		rlEnableVertexAttribute(location);
	};
	rlEnableVertexArray(vao);
	// A missing attribute reads the context's default, which raylib sets when it uploads the mesh (white for colors).
	attach(RL_DEFAULT_SHADER_ATTRIB_LOCATION_POSITION, 3, RL_FLOAT, false);
	attach(RL_DEFAULT_SHADER_ATTRIB_LOCATION_TEXCOORD, 2, RL_FLOAT, false);
	attach(RL_DEFAULT_SHADER_ATTRIB_LOCATION_NORMAL, 3, RL_FLOAT, false);
	attach(RL_DEFAULT_SHADER_ATTRIB_LOCATION_COLOR, 4, RL_UNSIGNED_BYTE, true);
	if (mesh.indices != nullptr) {
		rlEnableVertexBufferElement(mesh.vboId[RL_DEFAULT_SHADER_ATTRIB_LOCATION_INDICES]);
	}
	rlDisableVertexArray();
	rlDisableVertexBuffer();
	rlDisableVertexBufferElement();

	part.mesh = mesh;
	part.mesh.vaoId = vao;
	return true;
}

// The instanceable parts of loaded model `handle`, one per sub-mesh, built on first use. Empty when they can't be built.
std::vector<RenderMesh>& ModelParts(const int handle) {
	std::vector<RenderMesh>& parts = g_model_parts[static_cast<size_t>(handle)];
	if (!parts.empty()) return parts;
	const Model& model = g_models[static_cast<size_t>(handle)];
	for (int i = 0; i < model.meshCount; ++i) {
		RenderMesh part;
		if (!BuildModelPart(model.meshes[i], part)) {
			UnloadModelParts(parts);
			break;
		}
		parts.push_back(part);
	}
	return parts;
}

void ShutdownInstancedResources() {
	if (!g_inst.ready) return;
	for (std::vector<RenderMesh>& parts : g_model_parts) {
		UnloadModelParts(parts);
	}
	for (const RenderMesh& rm : g_render_meshes) {
		UnloadInstanceBuffers(rm);
		if (rm.mesh.vertexCount != 0) UnloadMesh(rm.mesh);
	}
	g_render_meshes.clear();
	UnloadShader(g_inst.shader);
	g_inst = InstancedState{};
}

// Texels across each clustered-light texture; the shaders read all three by index, row by row.
constexpr int kLightTextureWidth = 64;
constexpr int kClusterTextureWidth = 144;
constexpr int kLightIndexTextureWidth = 256;
constexpr int kTexelsPerLight = 4;
constexpr int kIndicesPerTexel = 4;

constexpr int RowsFor(const int texels, const int width) { return (texels + width - 1) / width; }

void InitLightClusterTextures() {
	const auto load = [](const int width, const int texels) {
		return rlLoadTexture(nullptr, width, RowsFor(texels, width), RL_PIXELFORMAT_UNCOMPRESSED_R32G32B32A32, 1);
	};
	constexpr int kMaxIndexTexels = kClusterCount * kMaxLightsPerCluster / kIndicesPerTexel;
	g_light_clusters.light_texture = load(kLightTextureWidth, kMaxVisibleLights * kTexelsPerLight);
	g_light_clusters.cluster_texture = load(kClusterTextureWidth, kClusterCount);
	g_light_clusters.index_texture = load(kLightIndexTextureWidth, kMaxIndexTexels);
}

void ShutdownLightClusterTextures() {
	rlUnloadTexture(g_light_clusters.light_texture);
	rlUnloadTexture(g_light_clusters.cluster_texture);
	rlUnloadTexture(g_light_clusters.index_texture);
	g_light_clusters = LightClusterState{};
}

// Uploads `texels` (four floats each) to the first rows of `texture` and leaves it bound to `unit`.
void UploadTexels(const unsigned int texture, const int unit, const int width, std::vector<float>& texels) {
	rlActiveTextureSlot(unit);
	rlEnableTexture(texture);
	const int rows = RowsFor(static_cast<int>(texels.size()) / 4, width);
	if (rows > 0) {
		texels.resize(static_cast<size_t>(rows) * static_cast<size_t>(width) * 4); // whole rows
		rlUpdateTexture(texture, 0, 0, width, rows, RL_PIXELFORMAT_UNCOMPRESSED_R32G32B32A32, texels.data());
	}
	rlActiveTextureSlot(0);
}

// Uploads the frame's light clusters in the layout lighting.glsl reads, and leaves the textures bound to their units for
// the pass. With no visible light the shaders skip the lookup, so only the binding happens.
void UploadLightClusters() {
	const LightClusters& clusters = g_light_clusters.clusters;
	std::vector<float>& texels = g_light_clusters.texels;

	texels.clear();
	for (const RenderLight& light : clusters.lights) {
		const glm::vec4 color = ToShaderColor(light.color, light.intensity);
		const glm::vec3& a = light.attenuation; // constant, linear, quadratic
		texels.insert(texels.end(), {light.position.x, light.position.y, light.position.z, light.range});
		texels.insert(texels.end(), {color.r, color.g, color.b, color.a});
		texels.insert(texels.end(), {a.x, a.y, a.z, 0.0f});
		texels.insert(texels.end(), {0.0f, 0.0f, 0.0f, 0.0f}); // room for a spot light's direction and cone
	}
	UploadTexels(g_light_clusters.light_texture, kLightTextureUnit, kLightTextureWidth, texels);

	texels.clear();
	if (!clusters.lights.empty()) {
		for (const ClusterRange& range : clusters.clusters) {
			texels.insert(texels.end(), {static_cast<float>(range.first), static_cast<float>(range.count), 0.0f, 0.0f});
		}
	}
	UploadTexels(g_light_clusters.cluster_texture, kClusterTextureUnit, kClusterTextureWidth, texels);

	texels.assign(clusters.indices.begin(), clusters.indices.end());
	texels.resize((texels.size() + kIndicesPerTexel - 1) / kIndicesPerTexel * kIndicesPerTexel); // whole texels
	UploadTexels(g_light_clusters.index_texture, kLightIndexTextureUnit, kLightIndexTextureWidth, texels);
}

// Calls `fn(shader, lighting_locs)` for every program that uses the scene lighting.
template<typename Fn>
void ForEachLitProgram(Fn fn) {
	if (g_lit.ready) fn(g_lit.shader, g_lit.lighting);
	if (g_skin.ready) fn(g_skin.shader, g_skin.lighting);
	if (g_inst.ready) fn(g_inst.shader, g_inst.lighting);
}

// (Re)allocates the per-instance VBOs on a RenderMesh when capacity must grow, attaching them to the
// mesh VAO with attribute divisor 1. instanceTransform occupies 4 consecutive vec4 attribute slots.
void EnsureInstanceBuffers(RenderMesh& rm, const int count) {
	if (count <= rm.instance_capacity && rm.transform_vbo != 0) return;

	rlEnableVertexArray(rm.mesh.vaoId);

	if (rm.transform_vbo != 0) rlUnloadVertexBuffer(rm.transform_vbo);
	if (rm.color_vbo != 0) rlUnloadVertexBuffer(rm.color_vbo);

	const auto tx = static_cast<unsigned int>(g_inst.attr_transform);
	rm.transform_vbo = rlLoadVertexBuffer(nullptr, count * static_cast<int>(sizeof(glm::mat4)), true);
	for (unsigned int c = 0; c < 4; ++c) {
		rlSetVertexAttribute(tx + c, 4, RL_FLOAT, false, sizeof(glm::mat4), static_cast<int>(c * sizeof(glm::vec4)));
		rlSetVertexAttributeDivisor(tx + c, 1);
		rlEnableVertexAttribute(tx + c);
	}

	const auto cl = static_cast<unsigned int>(g_inst.attr_color);
	rm.color_vbo = rlLoadVertexBuffer(nullptr, count * static_cast<int>(sizeof(glm::vec4)), true);
	rlSetVertexAttribute(cl, 4, RL_FLOAT, false, sizeof(glm::vec4), 0);
	rlSetVertexAttributeDivisor(cl, 1);
	rlEnableVertexAttribute(cl);

	rm.instance_capacity = count;
	rlDisableVertexArray();
}

// A tint as the instance-color attribute holds it.
glm::vec4 ToInstanceColor(const Rgba& c) { return ToShaderColor(c, static_cast<float>(c.a) / 255.0f); }

// Issues one instanced draw (plus an optional planar-shadow pass) for a group of same-key commands.
// `fallback_texture` shows when the material has no texture. Returns the number of GL draw calls made.
int DrawInstancedGroup(
	RenderMesh& rm,
	const DrawMaterial& material,
	const Texture2D& fallback_texture,
	const std::vector<glm::mat4>& transforms,
	const std::vector<glm::vec4>& colors
) {
	const int count = static_cast<int>(transforms.size());
	if (count == 0) return 0;

	EnsureInstanceBuffers(rm, count);
	rlUpdateVertexBuffer(rm.transform_vbo, transforms.data(), count * static_cast<int>(sizeof(glm::mat4)), 0);
	rlUpdateVertexBuffer(rm.color_vbo, colors.data(), count * static_cast<int>(sizeof(glm::vec4)), 0);

	rlEnableShader(g_inst.shader.id);

	// mvp = view * projection; the per-instance model matrix is applied inside the shader.
	const Matrix mat_view = rlGetMatrixModelview();
	const Matrix mat_proj = rlGetMatrixProjection();
	rlSetUniformMatrix(g_inst.loc_mvp, MatrixMultiply(mat_view, mat_proj));

	// The tint is carried per-instance, so colDiffuse stays white.
	const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
	if (g_inst.loc_col_diffuse >= 0) {
		SetShaderValue(g_inst.shader, g_inst.loc_col_diffuse, white, SHADER_UNIFORM_VEC4);
	}

	// Bind the albedo texture (or the fallback) to sampler slot 0.
	const Texture2D tex = ResolveTextureHandle(material.texture, fallback_texture);
	rlActiveTextureSlot(0);
	rlEnableTexture(tex.id);
	const int slot0 = 0;
	if (g_inst.shader.locs[SHADER_LOC_MAP_DIFFUSE] >= 0) {
		SetShaderValue(g_inst.shader, g_inst.shader.locs[SHADER_LOC_MAP_DIFFUSE], &slot0, SHADER_UNIFORM_INT);
	}

	constexpr float kOff = 0.0f;
	constexpr float kOn = 1.0f;
	SetShaderValue(g_inst.shader, g_inst.loc_shadow_pass, &kOff, SHADER_UNIFORM_FLOAT);
	const float unlit = material.unlit ? kOn : kOff;
	SetShaderValue(g_inst.shader, g_inst.loc_unlit, &unlit, SHADER_UNIFORM_FLOAT);
	SetShaderValue(g_inst.shader, g_inst.loc_alpha_cutoff, &material.alpha_cutoff, SHADER_UNIFORM_FLOAT);

	auto issue = [&] {
		rlEnableVertexArray(rm.mesh.vaoId);
		if (rm.mesh.indices != nullptr) {
			rlDrawVertexArrayElementsInstanced(0, rm.mesh.triangleCount * 3, nullptr, count);
		}
		else {
			rlDrawVertexArrayInstanced(0, rm.mesh.vertexCount, count);
		}
		rlDisableVertexArray();
	};

	{
		const RasterScope raster{false, material.double_sided, RasterScope::Flush::No};
		issue();
	}
	int draws = 1;

	if (material.cast_shadow && g_lit.shadows_enabled) {
		rlSetUniformMatrix(g_inst.loc_shadow_matrix, ToRayMatrix(g_lit.shadow_matrix));
		SetShaderValue(g_inst.shader, g_inst.loc_shadow_pass, &kOn, SHADER_UNIFORM_FLOAT);
		rlDisableDepthMask();
		issue();
		rlEnableDepthMask();
		SetShaderValue(g_inst.shader, g_inst.loc_shadow_pass, &kOff, SHADER_UNIFORM_FLOAT);
		++draws;
	}

	rlDisableTexture();
	rlDisableShader();
	return draws;
}

// ── Asset uploads ───────────────────────────────────────────────────────────────────────────────

// Uploads an image's pixels as a texture read with `sampler`. -1 for an image with no pixels (a file that failed to
// load: drawn untextured) or one the GPU refused.
int UploadImage(const assets::ImageData& image) {
	if (image.rgba.empty()) return -1;
	Image img{};
	img.data = const_cast<uint8_t*>(image.rgba.data()); // LoadTextureFromImage copies the pixels
	img.width = image.width;
	img.height = image.height;
	img.mipmaps = 1;
	img.format = PIXELFORMAT_UNCOMPRESSED_R8G8B8A8;
	Texture2D tex = ::LoadTextureFromImage(img);
	if (tex.id == 0) return -1;
	// A new texture samples nearest and repeats; set only what the sampler changes. SetTextureFilter reads
	// tex.mipmaps, so the chain is built first: bilinear over a chain samples within the nearest mip level.
	if (image.sampler.filter == platform::TextureFilter::Mipmapped) {
		::GenTextureMipmaps(&tex);
	}
	if (image.sampler.filter != platform::TextureFilter::Nearest) {
		::SetTextureFilter(tex, TEXTURE_FILTER_BILINEAR);
	}
	if (image.sampler.wrap == platform::TextureWrap::Clamp) {
		::SetTextureWrap(tex, TEXTURE_WRAP_CLAMP);
	}
	g_textures.push_back(tex);
	return static_cast<int>(g_textures.size() - 1);
}

void UnloadTextureHandle(const int handle) {
	if (handle < 0 || handle >= static_cast<int>(g_textures.size())) return;
	Texture2D& texture = g_textures[static_cast<size_t>(handle)];
	if (texture.id == 0) return;
	::UnloadTexture(texture);
	texture.id = 0; // slots are never reused, so a stale handle stays a safe no-op
}

// Loads a model file, routed through the lit shader. -1 when the file holds no meshes.
int LoadModelFile(const std::string& path) {
	const Model model = ::LoadModel(path.c_str());
	if (model.meshCount == 0) {
		spdlog::warn("[RaylibRenderer] Could not load model '{}'; it draws nothing", path);
		return -1;
	}
	if (g_lit.ready) {
		for (int i = 0; i < model.materialCount; ++i) {
			model.materials[i].shader = g_lit.shader;
		}
	}
	// raylib's material i + 1 is glTF material i; its material 0 is a default that no glTF material maps to.
	std::vector<bool> double_sided;
	if (const std::string ext = std::filesystem::path(path).extension().string(); ext == ".glb" || ext == ".gltf") {
		double_sided = platform::LoadGltfDoubleSidedMaterials(path);
		double_sided.insert(double_sided.begin(), false);
	}
	g_models.push_back(model);
	g_model_double_sided.push_back(std::move(double_sided));
	g_model_parts.emplace_back();
	return static_cast<int>(g_models.size() - 1);
}

void UnloadModelHandle(const int handle) {
	if (handle < 0 || handle >= static_cast<int>(g_models.size())) return;
	Model& model = g_models[static_cast<size_t>(handle)];
	if (model.meshCount == 0) return;
	UnloadModelParts(g_model_parts[static_cast<size_t>(handle)]);
	::UnloadModel(model);
	model.meshCount = 0;
	g_model_double_sided[static_cast<size_t>(handle)].clear();
}

// The 8-bit color of a 0..1 channel.
unsigned char ColorByte(const float channel) {
	return static_cast<unsigned char>(glm::clamp(channel, 0.0F, 1.0F) * 255.0F);
}

// Uploads a runtime mesh. Buffers come from raylib's allocator (MemAlloc), so raylib's UnloadMesh frees them with the
// matching one. -1 for an empty mesh or one past the 16-bit index limit (CreateMesh has logged it).
int UploadRuntimeMesh(const assets::MeshData& data) {
	if (data.positions.empty() || data.indices.empty() || data.positions.size() > assets::kMaxMeshVertices) return -1;
	const size_t count = data.positions.size();
	Mesh mesh{};
	mesh.vertexCount = static_cast<int>(count);
	mesh.triangleCount = static_cast<int>(data.indices.size()) / 3;
	mesh.vertices = static_cast<float*>(MemAlloc(static_cast<unsigned int>(count * 3 * sizeof(float))));
	for (size_t i = 0; i < count; ++i) {
		mesh.vertices[i * 3 + 0] = data.positions[i].x;
		mesh.vertices[i * 3 + 1] = data.positions[i].y;
		mesh.vertices[i * 3 + 2] = data.positions[i].z;
	}
	mesh.indices =
		static_cast<unsigned short*>(MemAlloc(static_cast<unsigned int>(data.indices.size() * sizeof(unsigned short))));
	for (size_t i = 0; i < data.indices.size(); ++i) {
		mesh.indices[i] = static_cast<unsigned short>(data.indices[i]);
	}
	// Vertices past the colors given are opaque white, past the UVs (0, 0).
	mesh.colors = static_cast<unsigned char*>(MemAlloc(static_cast<unsigned int>(count * 4)));
	for (size_t i = 0; i < count; ++i) {
		const glm::vec4 c = i < data.colors.size() ? data.colors[i] : glm::vec4(1.0F);
		mesh.colors[i * 4 + 0] = ColorByte(c.r);
		mesh.colors[i * 4 + 1] = ColorByte(c.g);
		mesh.colors[i * 4 + 2] = ColorByte(c.b);
		mesh.colors[i * 4 + 3] = ColorByte(c.a);
	}
	mesh.texcoords = static_cast<float*>(MemAlloc(static_cast<unsigned int>(count * 2 * sizeof(float))));
	for (size_t i = 0; i < count; ++i) {
		const glm::vec2 uv = i < data.uvs.size() ? data.uvs[i] : glm::vec2(0.0F);
		mesh.texcoords[i * 2 + 0] = uv.x;
		mesh.texcoords[i * 2 + 1] = uv.y;
	}
	::UploadMesh(&mesh, true); // dynamic, so a version bump rewrites the colors and UVs in place
	g_dynamic_meshes.push_back(mesh);
	return static_cast<int>(g_dynamic_meshes.size() - 1);
}

// Rewrites a runtime mesh's colors and UVs (its positions and indices are fixed for its life).
void UpdateRuntimeMesh(const int handle, const assets::MeshData& data) {
	if (handle < 0 || handle >= static_cast<int>(g_dynamic_meshes.size())) return;
	const Mesh& mesh = g_dynamic_meshes[static_cast<size_t>(handle)];
	if (mesh.vertexCount == 0) return;
	const int uvs = std::min(static_cast<int>(data.uvs.size()), mesh.vertexCount);
	for (int i = 0; i < uvs; ++i) {
		mesh.texcoords[i * 2 + 0] = data.uvs[static_cast<size_t>(i)].x;
		mesh.texcoords[i * 2 + 1] = data.uvs[static_cast<size_t>(i)].y;
	}
	UpdateMeshBuffer(mesh, 1, mesh.texcoords, uvs * 2 * static_cast<int>(sizeof(float)), 0);
	const int colors = std::min(static_cast<int>(data.colors.size()), mesh.vertexCount);
	for (int i = 0; i < colors; ++i) {
		const glm::vec4& c = data.colors[static_cast<size_t>(i)];
		mesh.colors[i * 4 + 0] = ColorByte(c.r);
		mesh.colors[i * 4 + 1] = ColorByte(c.g);
		mesh.colors[i * 4 + 2] = ColorByte(c.b);
		mesh.colors[i * 4 + 3] = ColorByte(c.a);
	}
	UpdateMeshBuffer(mesh, 3, mesh.colors, colors * 4, 0);
}

void UnloadRuntimeMesh(const int handle) {
	if (handle < 0 || handle >= static_cast<int>(g_dynamic_meshes.size())) return;
	Mesh& mesh = g_dynamic_meshes[static_cast<size_t>(handle)];
	if (mesh.vertexCount == 0) return;
	::UnloadMesh(mesh);
	mesh.vertexCount = 0;
}

int LoadAnimationSet(const std::string& path) {
	int count = 0;
	ModelAnimation* clips = ::LoadModelAnimations(path.c_str(), &count);
	if (clips == nullptr || count <= 0) {
		spdlog::error("[RaylibRenderer] No animation clips in '{}'", path);
		return -1;
	}
	g_skeletal_sets.push_back({.clips = clips, .count = count});
	return static_cast<int>(g_skeletal_sets.size() - 1);
}

void UnloadAnimationSet(const int handle) {
	if (handle < 0 || handle >= static_cast<int>(g_skeletal_sets.size())) return;
	SkeletalSet& set = g_skeletal_sets[static_cast<size_t>(handle)];
	if (set.clips == nullptr) return;
	::UnloadModelAnimations(set.clips, set.count);
	set = {};
}

int LoadFontFile(const std::string& path) {
	std::vector<int> codepoints(font::kMeasuredCodepoints.begin(), font::kMeasuredCodepoints.end());
	Font loaded = LoadFontEx(path.c_str(), font::kRasterSize, codepoints.data(), static_cast<int>(codepoints.size()));
	// LoadFontEx falls back to raylib's default font (not a failure it reports) when the file is missing.
	if (loaded.texture.id == 0 || loaded.texture.id == GetFontDefault().texture.id) {
		spdlog::warn("[RaylibRenderer] Could not load font '{}'; its text draws in the built-in font", path);
		return -1;
	}
	// Rasterized once at a large size, so mipmaps keep small UI text from shimmering when scaled down.
	GenTextureMipmaps(&loaded.texture);
	::SetTextureFilter(loaded.texture, TEXTURE_FILTER_TRILINEAR);
	g_fonts.push_back(loaded);
	return static_cast<int>(g_fonts.size() - 1);
}

void UnloadFontHandle(const int handle) {
	if (LoadedFont(handle) == nullptr) return;
	::UnloadFont(g_fonts[static_cast<size_t>(handle)]);
	g_fonts[static_cast<size_t>(handle)] = Font{};
}

const std::string& PathOf(const FrameAsset& asset) {
	static const std::string kNone;
	return asset.path != nullptr ? *asset.path : kNone;
}

// ── Drawing ─────────────────────────────────────────────────────────────────────────────────────

// The model matrix of a unit primitive drawn as shape `shape` of size `size` at `transform`.
glm::mat4 ShapeModel(const glm::mat4& transform, const glm::vec3 size) {
	return transform * glm::scale(glm::mat4(1.0F), size);
}

// A capsule as three unit meshes: the cylinder body (base at y = 0, so shifted down half its height) and two spheres.
struct CapsuleParts {
	glm::mat4 body;
	glm::mat4 top;
	glm::mat4 bottom;
};
CapsuleParts CapsuleOf(const glm::mat4& transform, const float radius, const float height) {
	const float half = height * 0.5F;
	return {
		.body = transform
				* glm::translate(glm::mat4(1.0F), {0.0F, -half, 0.0F})
				* glm::scale(glm::mat4(1.0F), {radius, height, radius}),
		.top = transform
			   * glm::translate(glm::mat4(1.0F), {0.0F, half, 0.0F})
			   * glm::scale(glm::mat4(1.0F), glm::vec3(radius)),
		.bottom = transform
				  * glm::translate(glm::mat4(1.0F), {0.0F, -half, 0.0F})
				  * glm::scale(glm::mat4(1.0F), glm::vec3(radius)),
	};
}

// Draws sub-mesh `part` of loaded model `handle` through `lit`, with the model's authored color, texture and
// double-sided flag under `material`.
void DrawModelPart(
	LitState& lit,
	const int handle,
	const int part,
	const glm::mat4& transform,
	const DrawMaterial& material
) {
	const Model& model = g_models[static_cast<size_t>(handle)];
	DrawLitMeshWithFallbackTexture(
		lit,
		model.meshes[part],
		transform,
		WithMeshDoubleSided(WithAuthoredColor(material, model, part), handle, model, part),
		MeshFallbackTexture(model, part)
	);
}

// Draws a canvas command list: the 2D list, with a clip stack for ScrollRect regions.
void DrawCanvasCommands(
	const std::vector<ui::UIDrawCommand>& commands,
	const AssetCache<int>& fonts,
	const auto& texture_of
) {
	std::vector<Rect> clip_stack;
	const auto intersect = [](const Rect a, const Rect b) {
		const float x0 = std::max(a.x, b.x);
		const float y0 = std::max(a.y, b.y);
		const float x1 = std::min(a.x + a.w, b.x + b.w);
		const float y1 = std::min(a.y + a.h, b.y + b.h);
		return Rect{.x = x0, .y = y0, .w = std::max(0.0F, x1 - x0), .h = std::max(0.0F, y1 - y0)};
	};
	const auto scissor = [](const Rect r) {
		BeginScissorMode(static_cast<int>(r.x), static_cast<int>(r.y), static_cast<int>(r.w), static_cast<int>(r.h));
	};
	using ui::UIDrawKind;
	for (const ui::UIDrawCommand& cmd : commands) {
		switch (cmd.kind) {
		case UIDrawKind::Rect: DrawRectangleRec(ToRay(cmd.rect), ToRay(cmd.color)); break;
		case UIDrawKind::RoundedRect: DrawRectangleRounded(ToRay(cmd.rect), cmd.roundness, 8, ToRay(cmd.color)); break;
		case UIDrawKind::RectLines: DrawRectangleLinesEx(ToRay(cmd.rect), cmd.thickness, ToRay(cmd.color)); break;
		case UIDrawKind::RoundedRectLines:
			DrawRectangleRoundedLinesEx(ToRay(cmd.rect), cmd.roundness, 8, cmd.thickness, ToRay(cmd.color));
			break;
		case UIDrawKind::Text:
		{
			const int* handle = fonts.Find(cmd.font);
			const Font* font = handle != nullptr ? LoadedFont(*handle) : nullptr;
			if (font == nullptr) {
				::DrawText(
					cmd.text.c_str(),
					static_cast<int>(cmd.p0.x),
					static_cast<int>(cmd.p0.y),
					static_cast<int>(cmd.font_size),
					ToRay(cmd.color)
				);
			}
			else {
				DrawTextEx(
					*font,
					cmd.text.c_str(),
					ToRay(cmd.p0),
					cmd.font_size,
					cmd.font_size * font::kGlyphSpacing,
					ToRay(cmd.color)
				);
			}
			break;
		}
		case UIDrawKind::Line: DrawLineEx(ToRay(cmd.p0), ToRay(cmd.p1), cmd.thickness, ToRay(cmd.color)); break;
		case UIDrawKind::Circle: DrawCircleV(ToRay(cmd.p0), cmd.radius, ToRay(cmd.color)); break;
		case UIDrawKind::TexturedRect:
		{
			const int texture = texture_of(cmd.texture);
			if (texture < 0
				|| texture >= static_cast<int>(g_textures.size())
				|| g_textures[static_cast<size_t>(texture)].id == 0) {
				DrawRectangleRec(ToRay(cmd.rect), ToRay(cmd.color));
				break;
			}
			// A source rect larger than the texture makes texels beyond it wrap (default REPEAT), so the art tiles at
			// 1:1 texel:pixel instead of stretching.
			DrawTexturePro(
				g_textures[static_cast<size_t>(texture)],
				ToRay(cmd.src),
				ToRay(cmd.rect),
				Vector2{.x = 0.0F, .y = 0.0F},
				0.0F,
				ToRay(cmd.color)
			);
			break;
		}
		case UIDrawKind::BeginClip:
		{
			const Rect region = clip_stack.empty() ? cmd.rect : intersect(clip_stack.back(), cmd.rect);
			clip_stack.push_back(region);
			scissor(region);
			break;
		}
		case UIDrawKind::EndClip:
			if (!clip_stack.empty()) clip_stack.pop_back();
			if (clip_stack.empty()) {
				EndScissorMode();
			}
			else {
				scissor(clip_stack.back());
			}
			break;
		}
	}
	if (!clip_stack.empty()) EndScissorMode(); // an unbalanced list leaves no scissor behind
}

// The unit primitive each batched shape draws with, indexing g_render_meshes (InitInstancedResources' order).
constexpr int kCubeMesh = 0;
constexpr int kSphereMesh = 1;
constexpr int kPlaneMesh = 2;
constexpr int kCylinderMesh = 3;

double MillisecondsSince(const std::chrono::steady_clock::time_point start) {
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

} // namespace

// ── RaylibRenderer ──────────────────────────────────────────────────────────────────────────────

RaylibRenderer::RaylibRenderer() {
	InitLightClusterTextures();
	InitLitResources();
	InitInstancedResources();
}

RaylibRenderer::~RaylibRenderer() {
	textures_.Clear([](const TextureEntry& t) { UnloadTextureHandle(t.handle); });
	meshes_.Clear([](const MeshEntry& m) {
		UnloadModelHandle(m.model);
		UnloadRuntimeMesh(m.runtime);
	});
	animationSets_.Clear([](const int set) { UnloadAnimationSet(set); });
	fonts_.Clear([](const int font) { UnloadFontHandle(font); });
	ShutdownInstancedResources();
	ShutdownLitResources();
	ShutdownLightClusterTextures();
	g_textures.clear();
	g_models.clear();
	g_model_double_sided.clear();
	g_model_parts.clear();
	g_dynamic_meshes.clear();
	g_skeletal_sets.clear();
	g_fonts.clear();
}

void RaylibRenderer::SyncAssets(const RenderFrame& frame) {
	profiling::Zone _zone{"Renderer::SyncAssets"};
	textures_.Sync(
		frame.assets,
		assets::AssetType::Texture,
		[](const FrameAsset& asset) {
			const auto& image = *static_cast<const assets::ImageData*>(asset.data);
			return TextureEntry{
				.handle = UploadImage(image),
				.width = image.width,
				.height = image.height,
				.sampler = image.sampler,
			};
		},
		[](const FrameAsset& asset, TextureEntry& entry) {
			const auto& image = *static_cast<const assets::ImageData*>(asset.data);
			const bool same_shape =
				entry.width == image.width && entry.height == image.height && entry.sampler == image.sampler;
			if (entry.handle >= 0 && same_shape && !image.rgba.empty()) {
				Texture2D& tex = g_textures[static_cast<size_t>(entry.handle)];
				::UpdateTexture(tex, image.rgba.data());
				if (tex.mipmaps > 1) ::GenTextureMipmaps(&tex); // the chain was built from the old pixels
				return;
			}
			UnloadTextureHandle(entry.handle);
			entry =
				{.handle = UploadImage(image), .width = image.width, .height = image.height, .sampler = image.sampler};
		},
		[](const TextureEntry& entry) { UnloadTextureHandle(entry.handle); },
		[](const FrameAsset& asset, const TextureEntry& entry) {
			const auto& image = *static_cast<const assets::ImageData*>(asset.data);
			return entry.sampler != image.sampler || entry.width != image.width || entry.height != image.height;
		}
	);
	meshes_.Sync(
		frame.assets,
		assets::AssetType::Mesh,
		[](const FrameAsset& asset) {
			if (asset.data != nullptr) {
				return MeshEntry{.runtime = UploadRuntimeMesh(*static_cast<const assets::MeshData*>(asset.data))};
			}
			return MeshEntry{.model = LoadModelFile(PathOf(asset))};
		},
		[](const FrameAsset& asset, MeshEntry& entry) {
			if (asset.data != nullptr)
				UpdateRuntimeMesh(entry.runtime, *static_cast<const assets::MeshData*>(asset.data));
		},
		[](const MeshEntry& entry) {
			UnloadModelHandle(entry.model);
			UnloadRuntimeMesh(entry.runtime);
		}
	);
	animationSets_.Sync(
		frame.assets,
		assets::AssetType::Animation,
		[](const FrameAsset& asset) { return LoadAnimationSet(PathOf(asset)); },
		[](const FrameAsset&, int&) {},
		[](const int set) { UnloadAnimationSet(set); }
	);
	fonts_.Sync(
		frame.assets,
		assets::AssetType::Font,
		[](const FrameAsset& asset) { return asset.path != nullptr ? LoadFontFile(*asset.path) : -1; },
		[](const FrameAsset&, int&) {},
		[](const int font) { UnloadFontHandle(font); }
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
	LightClusters& clusters = g_light_clusters.clusters;
	{
		const auto start = std::chrono::steady_clock::now();
		BuildLightClusters(frame.lights, MakeClusterView(view), clusters);
		stats_.light_cluster_ms = MillisecondsSince(start);
	}
	stats_.lights = static_cast<int>(std::ranges::count(frame.lights, LightKind::Point, &RenderLight::kind));
	stats_.lights_visible = static_cast<int>(clusters.lights.size());
	stats_.lights_dropped = clusters.dropped;
	stats_.lights_cluster_dropped = clusters.cluster_dropped;
	UploadLightClusters();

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

	const RenderLight sun = MainDirectionalLight(frame.lights);
	ForEachLitProgram([&](const Shader& shader, const LightingLocs& locs) {
		locs.Upload(shader, sun, frame.environment, stats_.lights_visible);
	});
	const glm::vec4 shadow_color = ToShaderColor(sun.shadow_color, static_cast<float>(sun.shadow_color.a) / 255.0F);
	if (g_lit.ready) {
		SetShaderValue(g_lit.shader, g_lit.loc_shadow_color, glm::value_ptr(shadow_color), SHADER_UNIFORM_VEC4);
	}
	if (g_skin.ready) {
		SetShaderValue(g_skin.shader, g_skin.loc_shadow_color, glm::value_ptr(shadow_color), SHADER_UNIFORM_VEC4);
	}
	if (g_inst.ready) {
		SetShaderValue(g_inst.shader, g_inst.loc_shadow_color, glm::value_ptr(shadow_color), SHADER_UNIFORM_VEC4);
	}

	// Shadows need a light that points down onto the ground plane. A small upward bias on the plane keeps projected
	// shadows from z-fighting the receiver.
	const glm::vec3 dir = glm::normalize(sun.direction);
	const bool shadows = sun.casts_shadows && dir.y < -0.05F;
	for (LitState* lit : {&g_lit, &g_skin}) {
		lit->shadows_enabled = shadows;
		if (shadows) lit->shadow_matrix = BuildShadowMatrix(dir, sun.shadow_ground_y + 0.01F);
	}
}

void RaylibRenderer::DrawDirect(const RenderFrame& frame, const uint32_t index, const bool translucent) {
	if (!g_lit.ready) return;
	const DrawItem& item = frame.draws[index];
	const DrawMaterial material = MaterialOf(frame, item);
	const DepthWriteScope depth{material};

	switch (item.shape) {
	case DrawShape::Cube: DrawLitMesh(g_lit.cube, ShapeModel(item.transform, item.shape_size), material); return;
	case DrawShape::Sphere: DrawLitMesh(g_lit.sphere, ShapeModel(item.transform, item.shape_size), material); return;
	case DrawShape::Quad:
		DrawLitMesh(g_lit.plane, ShapeModel(item.transform, {item.shape_size.x, 1.0F, item.shape_size.z}), material);
		return;
	case DrawShape::Capsule:
	{
		const CapsuleParts capsule = CapsuleOf(item.transform, item.shape_size.x, item.shape_size.y);
		DrawLitMesh(g_lit.cylinder, capsule.body, material);
		DrawLitMesh(g_lit.sphere, capsule.top, material);
		DrawLitMesh(g_lit.sphere, capsule.bottom, material);
		return;
	}
	case DrawShape::Mesh: break;
	}

	const MeshEntry* mesh = meshes_.Find(item.mesh);
	if (mesh == nullptr) return;
	if (mesh->runtime >= 0) {
		const Mesh& runtime = g_dynamic_meshes[static_cast<size_t>(mesh->runtime)];
		if (runtime.vertexCount != 0) DrawLitMesh(runtime, item.transform, material);
		return;
	}
	if (mesh->model < 0) return;
	Model& model = g_models[static_cast<size_t>(mesh->model)];
	const auto part = static_cast<int>(item.part);
	if (part >= model.meshCount) return;

	LitState* lit = &g_lit;
	if (item.extra != kNoExtra && item.extra < frame.skins.size()) {
		const SkinPose& pose = frame.skins[item.extra];
		const int* set = animationSets_.Find(pose.animation_set);
		const SkeletalSet* clips = set != nullptr && *set >= 0 ? &g_skeletal_sets[static_cast<size_t>(*set)] : nullptr;
		if (clips == nullptr || clips->clips == nullptr || pose.clip < 0 || pose.clip >= clips->count) return;
		if (!g_skin.ready || model.boneCount > kMaxSkinningBones) {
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
			if (model.meshes[part].boneMatrices != nullptr) lit = &g_skin;
		}
	}
	DrawModelPart(*lit, mesh->model, part, item.transform, material);
}

void RaylibRenderer::DrawBatch(const RenderFrame& frame) {
	profiling::Zone _zone{"Renderer::Batch"};
	commands_.clear();
	for (const uint32_t index : passes_.batched) {
		const DrawItem& item = frame.draws[index];
		const DrawMaterial material = MaterialOf(frame, item);
		switch (item.shape) {
		case DrawShape::Cube:
			commands_.push_back(
				{.mesh = kCubeMesh, .transform = ShapeModel(item.transform, item.shape_size), .material = material}
			);
			++stats_.queued_cubes;
			break;
		case DrawShape::Sphere:
			commands_.push_back(
				{.mesh = kSphereMesh, .transform = ShapeModel(item.transform, item.shape_size), .material = material}
			);
			++stats_.queued_spheres;
			break;
		case DrawShape::Quad:
			commands_.push_back({
				.mesh = kPlaneMesh,
				.transform = ShapeModel(item.transform, {item.shape_size.x, 1.0F, item.shape_size.z}),
				.material = material,
			});
			++stats_.queued_quads;
			break;
		case DrawShape::Capsule:
		{
			const CapsuleParts capsule = CapsuleOf(item.transform, item.shape_size.x, item.shape_size.y);
			commands_.push_back({.mesh = kCylinderMesh, .transform = capsule.body, .material = material});
			commands_.push_back({.mesh = kSphereMesh, .transform = capsule.top, .material = material});
			commands_.push_back({.mesh = kSphereMesh, .transform = capsule.bottom, .material = material});
			stats_.queued_capsules += 3; // three unit meshes per capsule
			break;
		}
		case DrawShape::Mesh:
		{
			const MeshEntry* mesh = meshes_.Find(item.mesh);
			if (mesh == nullptr || mesh->model < 0) break;
			commands_.push_back({
				.model = mesh->model,
				.part = static_cast<int>(item.part),
				.transform = item.transform,
				.material = material,
			});
			++stats_.queued_meshes;
			break;
		}
		}
	}
	stats_.queued = static_cast<int>(commands_.size());
	if (commands_.empty()) return;

	const auto t0 = std::chrono::steady_clock::now();
	const std::vector<RenderBatchGroup> groups = GroupRenderCommands(commands_, order_);
	stats_.group_ms = MillisecondsSince(t0);
	const auto t1 = std::chrono::steady_clock::now();

	for (const RenderBatchGroup& group : groups) {
		const RenderCommand& head = commands_[order_[group.begin]];
		const DrawMaterial& material = head.material;
		stats_.instances += static_cast<int>(group.count);

		if (head.model >= 0) {
			const Model& model = g_models[static_cast<size_t>(head.model)];
			const int part = head.part;
			if (part >= model.meshCount) continue; // unloaded, or a part the file doesn't hold
			std::vector<RenderMesh>* parts =
				g_inst.ready && IsInstanceable(material) ? &ModelParts(head.model) : nullptr;
			if (parts == nullptr || parts->empty()) {
				for (uint32_t k = 0; k < group.count; ++k) {
					const RenderCommand& cmd = commands_[order_[group.begin + k]];
					if (g_lit.ready) DrawModelPart(g_lit, cmd.model, part, cmd.transform, cmd.material);
				}
				stats_.draw_calls += static_cast<int>(group.count);
				continue;
			}
			transforms_.clear();
			colors_.clear();
			for (uint32_t k = 0; k < group.count; ++k) {
				const RenderCommand& cmd = commands_[order_[group.begin + k]];
				transforms_.push_back(cmd.transform);
				colors_.push_back(ToInstanceColor(WithAuthoredColor(cmd.material, model, part).tint));
			}
			stats_.draw_calls += DrawInstancedGroup(
				(*parts)[static_cast<size_t>(part)],
				WithMeshDoubleSided(material, head.model, model, part),
				MeshFallbackTexture(model, part),
				transforms_,
				colors_
			);
			continue;
		}

		RenderMesh& rm = g_render_meshes[static_cast<size_t>(head.mesh)];
		// Instancing draws filled faces; a wireframe group draws item by item, which sets the raster mode per mesh.
		if (!g_inst.ready || !IsInstanceable(material)) {
			for (uint32_t k = 0; k < group.count; ++k) {
				const RenderCommand& cmd = commands_[order_[group.begin + k]];
				if (g_lit.ready) DrawLitMesh(rm.mesh, cmd.transform, cmd.material);
			}
			stats_.draw_calls += static_cast<int>(group.count);
			continue;
		}
		transforms_.clear();
		colors_.clear();
		for (uint32_t k = 0; k < group.count; ++k) {
			const RenderCommand& cmd = commands_[order_[group.begin + k]];
			transforms_.push_back(cmd.transform);
			colors_.push_back(ToInstanceColor(cmd.material.tint));
		}
		stats_.draw_calls += DrawInstancedGroup(rm, material, g_lit.white, transforms_, colors_);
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
	ForEachLitProgram([&](const Shader& shader, const LightingLocs& locs) {
		locs.UploadCamera(shader, eye.position, eye.forward);
	});
	ApplyLighting(frame, view);

	Frustum frustum;
	frustum.FromViewProj(view.proj * view.view);
	SplitDrawPasses(frame, frustum, eye.position, passes_);
	stats_.culled = passes_.culled;

	posedModel_ = -1;
	posedSkin_ = kNoExtra;
	for (const uint32_t index : passes_.direct) {
		DrawDirect(frame, index, false);
	}
	// Lines join rlgl's batch, flushed with depth test and depth write on, so a line is hidden wherever drawn geometry
	// is nearer, and a translucent surface in front blends over it.
	for (const Line3D& line : frame.lines) {
		::DrawLine3D(ToRay(line.from), ToRay(line.to), ToRay(line.color));
	}
	DrawBatch(frame);
	// Translucent items last, farthest first, testing depth without writing it.
	for (const uint32_t index : passes_.translucent) {
		DrawDirect(frame, index, true);
	}
	::EndMode3D();
}

void RaylibRenderer::DrawCanvas(const RenderFrame& frame) const {
	profiling::Zone _zone{"Renderer::Canvas"};
	DrawCanvasCommands(frame.canvas, fonts_, [this](const flecs::entity_t texture) {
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
