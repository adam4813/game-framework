#include "raylib_gpu.hpp"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <glm/gtc/type_ptr.hpp>
#include <rlgl.h>
#include <spdlog/spdlog.h>

#include "engine/font/font.hpp"
#include "engine/platform/gltf_materials.hpp"
#include "engine/platform/raylib/raylib_canvas.hpp"
#include "engine/platform/shader_source.hpp"

// The RaylibGpu's resources: its programs, unit meshes and light textures, and the Asset tables.
namespace engine::render {

namespace {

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

// Texels across each clustered-light texture; the shaders read all three by index, row by row.
constexpr int kLightTextureWidth = 64;
constexpr int kClusterTextureWidth = 144;
constexpr int kLightIndexTextureWidth = 256;
constexpr int kTexelsPerLight = 4;
constexpr int kIndicesPerTexel = 4;

constexpr int RowsFor(const int texels, const int width) { return (texels + width - 1) / width; }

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

// Loads one lit program (vertex stage `vs` + fragment stage `fs`) into `lit`: the shader, its lighting uniform
// locations, the white fallback texture and the shared material. Returns false, leaving `lit` unchanged, when the
// shader fails to compile.
bool LoadLitProgram(LitState& lit, const std::string& vs, const std::string& fs) {
	const auto shader = LoadProgram(vs, fs);
	if (!shader) return false;
	lit.shader = *shader;

	// raylib binds matModel/matNormal/mvp/colDiffuse/texture0 automatically by name; resolve the custom uniforms here.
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

// The four unit primitives, in UnitMesh order.
std::array<Mesh, kUnitMeshCount> GenUnitMeshes() {
	std::array<Mesh, kUnitMeshCount> meshes{};
	meshes[kCubeMesh] = GenMeshCube(1.0f, 1.0f, 1.0f);
	meshes[kSphereMesh] = GenMeshSphere(1.0f, 24, 24);         // unit radius
	meshes[kPlaneMesh] = GenMeshPlane(1.0f, 1.0f, 1, 1);       // 1x1 on the XZ plane, +Y normal
	meshes[kCylinderMesh] = GenMeshCylinder(1.0f, 1.0f, 24); // unit radius, unit height, base at y = 0
	return meshes;
}

// The 8-bit color of a 0..1 channel.
unsigned char ColorByte(const float channel) {
	return static_cast<unsigned char>(glm::clamp(channel, 0.0F, 1.0F) * 255.0F);
}

// The table slot at `handle`, or null for -1 or an unknown handle.
template<typename T>
T* Slot(std::vector<T>& table, const int handle) {
	return handle >= 0 && static_cast<size_t>(handle) < table.size() ? &table[static_cast<size_t>(handle)] : nullptr;
}

template<typename T>
const T* Slot(const std::vector<T>& table, const int handle) {
	return handle >= 0 && static_cast<size_t>(handle) < table.size() ? &table[static_cast<size_t>(handle)] : nullptr;
}

} // namespace

// ── LightingLocs ────────────────────────────────────────────────────────────────────────────────

void LightingLocs::Resolve(const Shader& shader) {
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

void LightingLocs::UploadCamera(const Shader& shader, const glm::vec3 position, const glm::vec3 forward) const {
	SetShaderValue(shader, view_pos, glm::value_ptr(position), SHADER_UNIFORM_VEC3);
	SetShaderValue(shader, view_forward, glm::value_ptr(forward), SHADER_UNIFORM_VEC3);
}

void LightingLocs::Upload(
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

glm::vec4 ToShaderColor(const core::Rgba& c, const float w) {
	return {static_cast<float>(c.r) / 255.0f, static_cast<float>(c.g) / 255.0f, static_cast<float>(c.b) / 255.0f, w};
}

// ── Lifetime ────────────────────────────────────────────────────────────────────────────────────

RaylibGpu::RaylibGpu() {
	InitLightClusterTextures();
	InitLitResources();
	InitInstancedResources();
}

RaylibGpu::~RaylibGpu() {
	for (int i = 0; i < static_cast<int>(textures_.size()); ++i) UnloadTexture(i);
	for (int i = 0; i < static_cast<int>(models_.size()); ++i) UnloadModel(i);
	for (int i = 0; i < static_cast<int>(runtimeMeshes_.size()); ++i) UnloadRuntimeMesh(i);
	for (int i = 0; i < static_cast<int>(skeletalSets_.size()); ++i) UnloadAnimationSet(i);
	for (int i = 0; i < static_cast<int>(fonts_.size()); ++i) UnloadFont(i);
	ShutdownInstancedResources();
	ShutdownLitResources();
	ShutdownLightClusterTextures();
}

// Builds the lit programs, the unit meshes, the shared material and the white fallback texture. A shader load failure
// leaves lit_.ready false, and nothing 3D draws.
void RaylibGpu::InitLitResources() {
	if (!LoadLitProgram(lit_, ShaderPath("lit.vs"), ShaderPath("lit.fs"))) {
		TraceLog(LOG_WARNING, "[RaylibRenderer] Lit shader failed to load; 3D draws nothing");
		return;
	}
	units_ = GenUnitMeshes();
	lit_.ready = true;

	// The skinned program is optional: without it, skinned models draw in their bind pose.
	if (LoadLitProgram(skin_, ShaderPath("lit_skinned.vs"), ShaderPath("lit.fs"))) {
		skin_.shader.locs[SHADER_LOC_BONE_MATRICES] = GetShaderLocation(skin_.shader, "boneMatrices");
		skin_.material.shader = skin_.shader; // material holds a copy of the shader struct; refresh its locs
		skin_.ready = true;
	}
	else {
		TraceLog(LOG_WARNING, "[RaylibRenderer] Skinned lit shader failed to load; skinned models draw in bind pose");
	}
}

void RaylibGpu::ShutdownLitResources() {
	if (!lit_.ready) return;
	for (const Mesh& mesh : units_) UnloadMesh(mesh);
	units_ = {};
	// The material shares the program; unload the program once and drop the material's copy (its default map textures
	// are shared, too).
	::UnloadTexture(lit_.white);
	UnloadShader(lit_.shader);
	lit_ = LitState{};
	if (skin_.shader.id != 0) {
		::UnloadTexture(skin_.white);
		UnloadShader(skin_.shader);
	}
	skin_ = LitState{};
}

// Builds the instanced lit program and the batch's unit meshes. On a shader load failure inst_.ready stays false and
// the batch draws item by item.
void RaylibGpu::InitInstancedResources() {
	const auto shader = LoadProgram(ShaderPath("lit_inst.vs"), ShaderPath("lit.fs"));
	if (!shader) {
		TraceLog(LOG_WARNING, "[RaylibRenderer] Instanced shader failed to load; batching uses per-item draws");
		return;
	}
	inst_.shader = *shader;

	// Per-instance attribute locations are assigned by the linker; query them by name.
	inst_.attr_transform = GetShaderLocationAttrib(inst_.shader, "instanceTransform");
	inst_.attr_color = GetShaderLocationAttrib(inst_.shader, "instanceColor");
	// raylib auto-binds mvp/colDiffuse/texture0 into shader.locs; the rest are custom uniforms.
	inst_.loc_mvp = inst_.shader.locs[SHADER_LOC_MATRIX_MVP];
	inst_.loc_col_diffuse = inst_.shader.locs[SHADER_LOC_COLOR_DIFFUSE];
	inst_.lighting.Resolve(inst_.shader);
	inst_.loc_shadow_pass = GetShaderLocation(inst_.shader, "shadowPass");
	inst_.loc_unlit = GetShaderLocation(inst_.shader, "unlit");
	inst_.loc_alpha_cutoff = GetShaderLocation(inst_.shader, "alphaCutoff");
	inst_.loc_shadow_color = GetShaderLocation(inst_.shader, "shadowColor");
	inst_.loc_shadow_matrix = GetShaderLocation(inst_.shader, "shadowMatrix");

	if (inst_.attr_transform < 0 || inst_.attr_color < 0) {
		TraceLog(LOG_WARNING, "[RaylibRenderer] Instanced shader missing per-instance attributes; batching disabled");
		UnloadShader(inst_.shader);
		inst_ = InstancedState{};
		return;
	}

	const std::array<Mesh, kUnitMeshCount> meshes = GenUnitMeshes();
	for (int i = 0; i < kUnitMeshCount; ++i) {
		instancedUnits_[static_cast<size_t>(i)] = {.mesh = meshes[static_cast<size_t>(i)]};
	}
	inst_.ready = true;
}

void RaylibGpu::ShutdownInstancedResources() {
	if (!inst_.ready) return;
	for (std::vector<RenderMesh>& parts : modelParts_) {
		UnloadModelParts(parts);
	}
	for (const RenderMesh& rm : instancedUnits_) {
		UnloadInstanceBuffers(rm);
		if (rm.mesh.vertexCount != 0) UnloadMesh(rm.mesh);
	}
	instancedUnits_ = {};
	UnloadShader(inst_.shader);
	inst_ = InstancedState{};
}

void RaylibGpu::InitLightClusterTextures() {
	const auto load = [](const int width, const int texels) {
		return rlLoadTexture(nullptr, width, RowsFor(texels, width), RL_PIXELFORMAT_UNCOMPRESSED_R32G32B32A32, 1);
	};
	constexpr int kMaxIndexTexels = kClusterCount * kMaxLightsPerCluster / kIndicesPerTexel;
	lightTexture_ = load(kLightTextureWidth, kMaxVisibleLights * kTexelsPerLight);
	clusterTexture_ = load(kClusterTextureWidth, kClusterCount);
	lightIndexTexture_ = load(kLightIndexTextureWidth, kMaxIndexTexels);
}

void RaylibGpu::ShutdownLightClusterTextures() {
	rlUnloadTexture(lightTexture_);
	rlUnloadTexture(clusterTexture_);
	rlUnloadTexture(lightIndexTexture_);
	lightTexture_ = clusterTexture_ = lightIndexTexture_ = 0;
}

// ── Lighting ────────────────────────────────────────────────────────────────────────────────────

template<typename Fn>
void RaylibGpu::ForEachLitProgram(Fn fn) {
	if (lit_.ready) fn(lit_.shader, lit_.lighting, lit_.loc_shadow_color);
	if (skin_.ready) fn(skin_.shader, skin_.lighting, skin_.loc_shadow_color);
	if (inst_.ready) fn(inst_.shader, inst_.lighting, inst_.loc_shadow_color);
}

void RaylibGpu::UploadCamera(const glm::vec3 position, const glm::vec3 forward) {
	ForEachLitProgram([&](const Shader& shader, const LightingLocs& locs, int) {
		locs.UploadCamera(shader, position, forward);
	});
}

void RaylibGpu::UploadLighting(const RenderLight& sun, const RenderEnvironment& environment) {
	UploadLightClusters();
	const int visible = static_cast<int>(clusters.lights.size());
	const glm::vec4 shadow_color = ToShaderColor(sun.shadow_color, static_cast<float>(sun.shadow_color.a) / 255.0F);
	ForEachLitProgram([&](const Shader& shader, const LightingLocs& locs, const int shadow_color_loc) {
		locs.Upload(shader, sun, environment, visible);
		SetShaderValue(shader, shadow_color_loc, glm::value_ptr(shadow_color), SHADER_UNIFORM_VEC4);
	});

	// Shadows need a light that points down onto the ground plane. A small upward bias on the plane keeps projected
	// shadows from z-fighting the receiver.
	const glm::vec3 dir = glm::normalize(sun.direction);
	const bool shadows = sun.casts_shadows && dir.y < -0.05F;
	for (LitState* lit : {&lit_, &skin_}) {
		lit->shadows_enabled = shadows;
		if (shadows) lit->shadow_matrix = BuildShadowMatrix(dir, sun.shadow_ground_y + 0.01F);
	}
}

// Uploads the Frame's light clusters in the layout lighting.glsl reads, and leaves the textures bound to their units for
// the pass. With no visible light the shaders skip the lookup, so only the binding happens.
void RaylibGpu::UploadLightClusters() {
	std::vector<float>& texels = texels_;

	texels.clear();
	for (const RenderLight& light : clusters.lights) {
		const glm::vec4 color = ToShaderColor(light.color, light.intensity);
		const glm::vec3& a = light.attenuation; // constant, linear, quadratic
		texels.insert(texels.end(), {light.position.x, light.position.y, light.position.z, light.range});
		texels.insert(texels.end(), {color.r, color.g, color.b, color.a});
		texels.insert(texels.end(), {a.x, a.y, a.z, 0.0f});
		texels.insert(texels.end(), {0.0f, 0.0f, 0.0f, 0.0f}); // room for a spot light's direction and cone
	}
	UploadTexels(lightTexture_, kLightTextureUnit, kLightTextureWidth, texels);

	texels.clear();
	if (!clusters.lights.empty()) {
		for (const ClusterRange& range : clusters.clusters) {
			texels.insert(texels.end(), {static_cast<float>(range.first), static_cast<float>(range.count), 0.0f, 0.0f});
		}
	}
	UploadTexels(clusterTexture_, kClusterTextureUnit, kClusterTextureWidth, texels);

	texels.assign(clusters.indices.begin(), clusters.indices.end());
	texels.resize((texels.size() + kIndicesPerTexel - 1) / kIndicesPerTexel * kIndicesPerTexel); // whole texels
	UploadTexels(lightIndexTexture_, kLightIndexTextureUnit, kLightIndexTextureWidth, texels);
}

// ── Assets ──────────────────────────────────────────────────────────────────────────────────────

int RaylibGpu::UploadImage(const assets::ImageData& image) {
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
	textures_.push_back(tex);
	return static_cast<int>(textures_.size() - 1);
}

void RaylibGpu::UpdateImage(const int handle, const assets::ImageData& image) {
	Texture2D* tex = Slot(textures_, handle);
	if (tex == nullptr || tex->id == 0 || image.rgba.empty()) return;
	::UpdateTexture(*tex, image.rgba.data());
	if (tex->mipmaps > 1) ::GenTextureMipmaps(tex); // the chain was built from the old pixels
}

void RaylibGpu::UnloadTexture(const int handle) {
	Texture2D* texture = Slot(textures_, handle);
	if (texture == nullptr || texture->id == 0) return;
	::UnloadTexture(*texture);
	texture->id = 0;
}

int RaylibGpu::LoadModelFile(const std::string& path) {
	const Model model = ::LoadModel(path.c_str());
	if (model.meshCount == 0) {
		spdlog::warn("[RaylibRenderer] Could not load model '{}'; it draws nothing", path);
		return -1;
	}
	if (lit_.ready) {
		for (int i = 0; i < model.materialCount; ++i) {
			model.materials[i].shader = lit_.shader;
		}
	}
	// raylib's material i + 1 is glTF material i; its material 0 is a default that no glTF material maps to.
	std::vector<bool> double_sided;
	if (const std::string ext = std::filesystem::path(path).extension().string(); ext == ".glb" || ext == ".gltf") {
		double_sided = platform::LoadGltfDoubleSidedMaterials(path);
		double_sided.insert(double_sided.begin(), false);
	}
	models_.push_back(model);
	modelDoubleSided_.push_back(std::move(double_sided));
	modelParts_.emplace_back();
	return static_cast<int>(models_.size() - 1);
}

void RaylibGpu::UnloadModel(const int handle) {
	Model* model = LoadedModel(handle);
	if (model == nullptr) return;
	UnloadModelParts(modelParts_[static_cast<size_t>(handle)]);
	::UnloadModel(*model);
	model->meshCount = 0;
	modelDoubleSided_[static_cast<size_t>(handle)].clear();
}

// Buffers come from raylib's allocator (MemAlloc), so raylib's UnloadMesh frees them with the matching one.
int RaylibGpu::UploadRuntimeMesh(const assets::MeshData& data) {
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
	runtimeMeshes_.push_back(mesh);
	return static_cast<int>(runtimeMeshes_.size() - 1);
}

void RaylibGpu::UpdateRuntimeMesh(const int handle, const assets::MeshData& data) {
	const Mesh* loaded = LoadedRuntimeMesh(handle);
	if (loaded == nullptr) return;
	const Mesh& mesh = *loaded;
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

void RaylibGpu::UnloadRuntimeMesh(const int handle) {
	Mesh* mesh = Slot(runtimeMeshes_, handle);
	if (mesh == nullptr || mesh->vertexCount == 0) return;
	::UnloadMesh(*mesh);
	mesh->vertexCount = 0;
}

int RaylibGpu::LoadAnimationSet(const std::string& path) {
	int count = 0;
	ModelAnimation* clips = ::LoadModelAnimations(path.c_str(), &count);
	if (clips == nullptr || count <= 0) {
		spdlog::error("[RaylibRenderer] No animation clips in '{}'", path);
		return -1;
	}
	skeletalSets_.push_back({.clips = clips, .count = count});
	return static_cast<int>(skeletalSets_.size() - 1);
}

void RaylibGpu::UnloadAnimationSet(const int handle) {
	SkeletalSet* set = Slot(skeletalSets_, handle);
	if (set == nullptr || set->clips == nullptr) return;
	::UnloadModelAnimations(set->clips, set->count);
	*set = {};
}

int RaylibGpu::LoadFontFile(const std::string& path) {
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
	fonts_.push_back(loaded);
	return static_cast<int>(fonts_.size() - 1);
}

void RaylibGpu::UnloadFont(const int handle) {
	if (LoadedFont(handle) == nullptr) return;
	::UnloadFont(fonts_[static_cast<size_t>(handle)]);
	fonts_[static_cast<size_t>(handle)] = Font{};
}

const Texture2D* RaylibGpu::LoadedTexture(const int handle) const {
	const Texture2D* texture = Slot(textures_, handle);
	return texture != nullptr && texture->id != 0 ? texture : nullptr;
}

Model* RaylibGpu::LoadedModel(const int handle) {
	Model* model = Slot(models_, handle);
	return model != nullptr && model->meshCount != 0 ? model : nullptr;
}

const Mesh* RaylibGpu::LoadedRuntimeMesh(const int handle) const {
	const Mesh* mesh = Slot(runtimeMeshes_, handle);
	return mesh != nullptr && mesh->vertexCount != 0 ? mesh : nullptr;
}

const SkeletalSet* RaylibGpu::LoadedAnimationSet(const int handle) const {
	const SkeletalSet* set = Slot(skeletalSets_, handle);
	return set != nullptr && set->clips != nullptr ? set : nullptr;
}

const Font* RaylibGpu::LoadedFont(const int handle) const {
	const Font* font = Slot(fonts_, handle);
	return font != nullptr && font->texture.id != 0 ? font : nullptr;
}

} // namespace engine::render
