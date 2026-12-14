#include "raylib_gpu.hpp"

#include <algorithm>
#include <vector>

#include <glm/glm.hpp>
#include <raymath.h>
#include <rlgl.h>

#include "engine/font/font.hpp"

// The RaylibGpu's draws: lit meshes, GPU-instanced groups, and the 2D list.
namespace engine::render {

namespace {

using core::Rect;
using core::Rgba;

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

Color ToRay(const Rgba& c) { return Color{.r = c.r, .g = c.g, .b = c.b, .a = c.a}; }

Rectangle ToRay(const Rect& r) { return Rectangle{.x = r.x, .y = r.y, .width = r.w, .height = r.h}; }

Vector2 ToRay(const glm::vec2& v) { return Vector2{.x = v.x, .y = v.y}; }

// A tint as the instance-color attribute holds it.
glm::vec4 ToInstanceColor(const Rgba& c) { return ToShaderColor(c, static_cast<float>(c.a) / 255.0f); }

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

// `material` with its tint multiplied by the base color model mesh `i` was authored with (a glTF baseColorFactor), so
// an untextured model keeps its own colors under the entity's tint. White (the default Material color) leaves the
// authored colors untouched.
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

} // namespace

DepthWriteScope::DepthWriteScope(const DrawMaterial& material) : off(!material.depth_write) {
	if (!off) {
		return;
	}
	rlDrawRenderBatchActive();
	rlDisableDepthMask();
}

DepthWriteScope::~DepthWriteScope() {
	if (!off) {
		return;
	}
	rlDrawRenderBatchActive();
	rlEnableDepthMask();
}

// ── Direct draws ────────────────────────────────────────────────────────────────────────────────

Texture2D RaylibGpu::TextureOr(const int handle, const Texture2D& fallback) const {
	const Texture2D* texture = LoadedTexture(handle);
	return texture != nullptr ? *texture : fallback;
}

// Draws `mesh` through `lit`, then an optional planar projected shadow. `fallback_texture` shows when the material has
// no texture.
void RaylibGpu::DrawLitMesh(
	LitState& lit,
	const Mesh& mesh,
	const glm::mat4& model,
	const DrawMaterial& material,
	const Texture2D& fallback_texture
) {
	lit.material.maps[MATERIAL_MAP_DIFFUSE].color = ToRay(material.tint);
	lit.material.maps[MATERIAL_MAP_DIFFUSE].texture = TextureOr(material.texture, fallback_texture);

	constexpr float kOff = 0.0f;
	constexpr float kOn = 1.0f;
	SetShaderValue(lit.shader, lit.loc_shadow_pass, &kOff, SHADER_UNIFORM_FLOAT);
	// Wire edges carry the faces' normals, so lighting them leaves the edges on a lit scene's dark side near black
	// and unreadable. Draw them at the flat tint instead.
	const float unlit = (material.unlit || material.wireframe) ? kOn : kOff;
	SetShaderValue(lit.shader, lit.loc_unlit, &unlit, SHADER_UNIFORM_FLOAT);
	SetShaderValue(lit.shader, lit.loc_alpha_cutoff, &material.alpha_cutoff, SHADER_UNIFORM_FLOAT);

	if (material.wireframe) {
		DrawMeshWithMaterial(mesh, lit.material, model, true, material.double_sided);
		return;
	}

	DrawMeshWithMaterial(mesh, lit.material, model, false, material.double_sided);

	if (material.cast_shadow && lit.shadows_enabled) {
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

void RaylibGpu::DrawUnit(const UnitMesh mesh, const glm::mat4& model, const DrawMaterial& material) {
	if (!lit_.ready) return;
	DrawLitMesh(lit_, units_[mesh], model, material, lit_.white);
}

void RaylibGpu::DrawRuntimeMesh(const Mesh& mesh, const glm::mat4& model, const DrawMaterial& material) {
	if (!lit_.ready) return;
	DrawLitMesh(lit_, mesh, model, material, lit_.white);
}

bool RaylibGpu::HasModelPart(const int handle, const int part) {
	const Model* model = LoadedModel(handle);
	return model != nullptr && part >= 0 && part < model->meshCount;
}

// The diffuse texture a model's mesh `i` was authored with, or the white texture when it has none.
Texture2D RaylibGpu::MeshFallbackTexture(const Model& model, const int i) const {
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
	return lit_.white;
}

// `material` for mesh `i` of loaded model `handle`, made double-sided when that mesh's glTF material is.
DrawMaterial
RaylibGpu::WithMeshDoubleSided(const DrawMaterial& material, const int handle, const Model& model, const int i) const {
	DrawMaterial result = material;
	if (model.meshMaterial == nullptr) {
		return result;
	}
	const std::vector<bool>& flags = modelDoubleSided_[static_cast<size_t>(handle)];
	const int index = model.meshMaterial[i];
	if (index >= 0 && index < static_cast<int>(flags.size()) && flags[static_cast<size_t>(index)]) {
		result.double_sided = true;
	}
	return result;
}

void RaylibGpu::DrawModelPart(
	const int handle,
	const int part,
	const glm::mat4& transform,
	const DrawMaterial& material,
	const bool skinned
) {
	if (!lit_.ready || !HasModelPart(handle, part)) return;
	const Model& model = models_[static_cast<size_t>(handle)];
	DrawLitMesh(
		skinned && skin_.ready ? skin_ : lit_,
		model.meshes[part],
		transform,
		WithMeshDoubleSided(WithAuthoredColor(material, model, part), handle, model, part),
		MeshFallbackTexture(model, part)
	);
}

// ── Instanced draws ─────────────────────────────────────────────────────────────────────────────

void RaylibGpu::UnloadInstanceBuffers(const RenderMesh& rm) {
	if (rm.transform_vbo != 0) rlUnloadVertexBuffer(rm.transform_vbo);
	if (rm.color_vbo != 0) rlUnloadVertexBuffer(rm.color_vbo);
}

void RaylibGpu::UnloadModelParts(std::vector<RenderMesh>& parts) {
	for (const RenderMesh& rm : parts) {
		UnloadInstanceBuffers(rm);
		rlUnloadVertexArray(rm.mesh.vaoId);
	}
	parts.clear();
}

// The instanceable parts of loaded model `handle`, one per sub-mesh, built on first use. Empty when they can't be built.
std::vector<RenderMesh>& RaylibGpu::ModelParts(const int handle) {
	std::vector<RenderMesh>& parts = modelParts_[static_cast<size_t>(handle)];
	if (!parts.empty()) return parts;
	const Model& model = models_[static_cast<size_t>(handle)];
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

// (Re)allocates the per-instance VBOs on a RenderMesh when capacity must grow, attaching them to the mesh VAO with
// attribute divisor 1. instanceTransform occupies 4 consecutive vec4 attribute slots.
void RaylibGpu::EnsureInstanceBuffers(RenderMesh& rm, const int count) {
	if (count <= rm.instance_capacity && rm.transform_vbo != 0) return;

	rlEnableVertexArray(rm.mesh.vaoId);

	if (rm.transform_vbo != 0) rlUnloadVertexBuffer(rm.transform_vbo);
	if (rm.color_vbo != 0) rlUnloadVertexBuffer(rm.color_vbo);

	const auto tx = static_cast<unsigned int>(inst_.attr_transform);
	rm.transform_vbo = rlLoadVertexBuffer(nullptr, count * static_cast<int>(sizeof(glm::mat4)), true);
	for (unsigned int c = 0; c < 4; ++c) {
		rlSetVertexAttribute(tx + c, 4, RL_FLOAT, false, sizeof(glm::mat4), static_cast<int>(c * sizeof(glm::vec4)));
		rlSetVertexAttributeDivisor(tx + c, 1);
		rlEnableVertexAttribute(tx + c);
	}

	const auto cl = static_cast<unsigned int>(inst_.attr_color);
	rm.color_vbo = rlLoadVertexBuffer(nullptr, count * static_cast<int>(sizeof(glm::vec4)), true);
	rlSetVertexAttribute(cl, 4, RL_FLOAT, false, sizeof(glm::vec4), 0);
	rlSetVertexAttributeDivisor(cl, 1);
	rlEnableVertexAttribute(cl);

	rm.instance_capacity = count;
	rlDisableVertexArray();
}

int RaylibGpu::DrawUnitInstances(
	const UnitMesh mesh,
	const DrawMaterial& material,
	const std::span<const glm::mat4> transforms,
	const std::span<const Rgba> tints
) {
	instanceColors_.clear();
	for (const Rgba& tint : tints) {
		instanceColors_.push_back(ToInstanceColor(tint));
	}
	return DrawInstances(instancedUnits_[mesh], material, lit_.white, transforms);
}

int RaylibGpu::DrawModelPartInstances(
	const int handle,
	const int part,
	const DrawMaterial& material,
	const std::span<const glm::mat4> transforms,
	const std::span<const Rgba> tints
) {
	std::vector<RenderMesh>& parts = ModelParts(handle);
	if (parts.empty()) return -1;
	const Model& model = models_[static_cast<size_t>(handle)];
	instanceColors_.clear();
	for (const Rgba& tint : tints) {
		DrawMaterial tinted = material;
		tinted.tint = tint;
		instanceColors_.push_back(ToInstanceColor(WithAuthoredColor(tinted, model, part).tint));
	}
	return DrawInstances(
		parts[static_cast<size_t>(part)],
		WithMeshDoubleSided(material, handle, model, part),
		MeshFallbackTexture(model, part),
		transforms
	);
}

// Issues one instanced draw (plus an optional planar-shadow pass) of `rm` at each of `transforms`, colored by
// instanceColors_. `fallback_texture` shows when the material has no texture. Returns the number of GL draw calls made.
int RaylibGpu::DrawInstances(
	RenderMesh& rm,
	const DrawMaterial& material,
	const Texture2D& fallback_texture,
	const std::span<const glm::mat4> transforms
) {
	const int count = static_cast<int>(transforms.size());
	if (count == 0) return 0;

	EnsureInstanceBuffers(rm, count);
	rlUpdateVertexBuffer(rm.transform_vbo, transforms.data(), count * static_cast<int>(sizeof(glm::mat4)), 0);
	rlUpdateVertexBuffer(rm.color_vbo, instanceColors_.data(), count * static_cast<int>(sizeof(glm::vec4)), 0);

	rlEnableShader(inst_.shader.id);

	// mvp = view * projection; the per-instance model matrix is applied inside the shader.
	const Matrix mat_view = rlGetMatrixModelview();
	const Matrix mat_proj = rlGetMatrixProjection();
	rlSetUniformMatrix(inst_.loc_mvp, MatrixMultiply(mat_view, mat_proj));

	// The tint is carried per-instance, so colDiffuse stays white.
	const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
	if (inst_.loc_col_diffuse >= 0) {
		SetShaderValue(inst_.shader, inst_.loc_col_diffuse, white, SHADER_UNIFORM_VEC4);
	}

	// Bind the albedo texture (or the fallback) to sampler slot 0.
	const Texture2D tex = TextureOr(material.texture, fallback_texture);
	rlActiveTextureSlot(0);
	rlEnableTexture(tex.id);
	const int slot0 = 0;
	if (inst_.shader.locs[SHADER_LOC_MAP_DIFFUSE] >= 0) {
		SetShaderValue(inst_.shader, inst_.shader.locs[SHADER_LOC_MAP_DIFFUSE], &slot0, SHADER_UNIFORM_INT);
	}

	constexpr float kOff = 0.0f;
	constexpr float kOn = 1.0f;
	SetShaderValue(inst_.shader, inst_.loc_shadow_pass, &kOff, SHADER_UNIFORM_FLOAT);
	const float unlit = material.unlit ? kOn : kOff;
	SetShaderValue(inst_.shader, inst_.loc_unlit, &unlit, SHADER_UNIFORM_FLOAT);
	SetShaderValue(inst_.shader, inst_.loc_alpha_cutoff, &material.alpha_cutoff, SHADER_UNIFORM_FLOAT);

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

	if (material.cast_shadow && lit_.shadows_enabled) {
		rlSetUniformMatrix(inst_.loc_shadow_matrix, ToRayMatrix(lit_.shadow_matrix));
		SetShaderValue(inst_.shader, inst_.loc_shadow_pass, &kOn, SHADER_UNIFORM_FLOAT);
		rlDisableDepthMask();
		issue();
		rlEnableDepthMask();
		SetShaderValue(inst_.shader, inst_.loc_shadow_pass, &kOff, SHADER_UNIFORM_FLOAT);
		++draws;
	}

	rlDisableTexture();
	rlDisableShader();
	return draws;
}

// ── 2D ──────────────────────────────────────────────────────────────────────────────────────────

void RaylibGpu::DrawCanvas(
	const std::span<const ui::UIDrawCommand> commands,
	const AssetCache<int>& fonts,
	const std::function<int(flecs::entity_t)>& texture_of
) const {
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
		case UIDrawKind::Triangle:
		{
			// raylib culls a clockwise triangle, so put the vertices in counter-clockwise screen order.
			const glm::vec2 e1 = cmd.p1 - cmd.p0;
			const glm::vec2 e2 = cmd.p2 - cmd.p0;
			const bool clockwise = e1.x * e2.y - e1.y * e2.x > 0.0F;
			DrawTriangle(
				ToRay(cmd.p0),
				ToRay(clockwise ? cmd.p2 : cmd.p1),
				ToRay(clockwise ? cmd.p1 : cmd.p2),
				ToRay(cmd.color)
			);
			break;
		}
		case UIDrawKind::TexturedRect:
		{
			const Texture2D* texture = LoadedTexture(texture_of(cmd.texture));
			if (texture == nullptr) {
				DrawRectangleRec(ToRay(cmd.rect), ToRay(cmd.color));
				break;
			}
			// A source rect larger than the texture makes texels beyond it wrap (default REPEAT), so the art tiles at
			// 1:1 texel:pixel instead of stretching.
			DrawTexturePro(
				*texture,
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

} // namespace engine::render
