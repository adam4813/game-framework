#include "gltf_importer.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <set>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <glm/gtc/type_ptr.hpp>
#include <glm/gtx/matrix_decompose.hpp>

// The program's one copy of cgltf.
#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

#include "engine/core/core.hpp"

namespace engine::assets {

namespace {

// Extensions whose data the importer can't decode: the file fails, even when it only uses them.
constexpr std::array<std::string_view, 4> kUndecodableExtensions = {
	"KHR_draco_mesh_compression",
	"EXT_meshopt_compression",
	"KHR_meshopt_compression",
	"KHR_texture_basisu",
};

// A required extension the importer reads (KHR_mesh_quantization) or may ignore with a warning.
bool RequiredExtensionIsSupported(const std::string_view name) {
	return name == "KHR_mesh_quantization" || name == "KHR_texture_transform" || name.starts_with("KHR_materials_");
}

struct CgltfDeleter {
	void operator()(cgltf_data* data) const { cgltf_free(data); }
};
using GltfData = std::unique_ptr<cgltf_data, CgltfDeleter>;

// Parses the .glb/.gltf file at `path` (its JSON: nodes, meshes, materials, animations). Null when the file is missing
// or fails to parse.
GltfData ParseGltf(const std::string& path) {
	constexpr cgltf_options options{};
	cgltf_data* data = nullptr;
	if (cgltf_parse_file(&options, path.c_str(), &data) != cgltf_result_success) return nullptr;
	return GltfData{data};
}

// A parsed file with its buffers loaded, or why it can't be used; `warnings` collects what the file uses that is ignored.
std::expected<GltfData, std::string> Open(const std::string& path, std::vector<std::string>& warnings) {
	GltfData data = ParseGltf(path);
	if (data == nullptr) return std::unexpected("can't read '" + path + "': missing, or not a glTF file");
	for (cgltf_size i = 0; i < data->extensions_used_count; ++i) {
		const std::string_view name = data->extensions_used[i];
		if (std::ranges::find(kUndecodableExtensions, name) != kUndecodableExtensions.end()) {
			return std::unexpected(
				"'" + path + "' uses " + std::string{name} + ", which the engine can't decode; re-export it without"
			);
		}
		if (name == "KHR_texture_transform"
			|| (name.starts_with("KHR_materials_") && name != "KHR_materials_emissive_strength")) {
			warnings.push_back(std::string{name} + " is ignored");
		}
	}
	for (cgltf_size i = 0; i < data->extensions_required_count; ++i) {
		const std::string_view name = data->extensions_required[i];
		if (!RequiredExtensionIsSupported(name)) {
			return std::unexpected(
				"'"
				+ path
				+ "' requires "
				+ std::string{name}
				+ ", which the engine doesn't support; re-export it without"
			);
		}
	}
	constexpr cgltf_options options{};
	if (cgltf_load_buffers(&options, data.get(), path.c_str()) != cgltf_result_success) {
		return std::unexpected("can't load the buffers of '" + path + "'");
	}
	return data;
}

// Every float of `accessor` (sparse and normalized integers included), `cgltf_num_components` per element.
std::vector<float> Floats(const cgltf_accessor& accessor) {
	std::vector<float> out(accessor.count * cgltf_num_components(accessor.type));
	if (cgltf_accessor_unpack_floats(&accessor, out.data(), out.size()) != out.size()) return {};
	return out;
}

const cgltf_accessor* FindAttribute(const cgltf_primitive& prim, const cgltf_attribute_type type, const int index = 0) {
	for (cgltf_size a = 0; a < prim.attributes_count; ++a) {
		if (prim.attributes[a].type == type && prim.attributes[a].index == index) return prim.attributes[a].data;
	}
	return nullptr;
}

// The primitive's triangles as a list of vertex indices: strips and fans converted, a primitive with no indices
// numbered in vertex order. Triangles naming a vertex past `vertex_count` are dropped.
std::vector<uint32_t> TriangleList(const cgltf_primitive& prim, const size_t vertex_count) {
	std::vector<uint32_t> source;
	if (prim.indices != nullptr) {
		source.resize(prim.indices->count);
		for (cgltf_size i = 0; i < prim.indices->count; ++i) {
			source[i] = static_cast<uint32_t>(cgltf_accessor_read_index(prim.indices, i));
		}
	}
	else {
		source.resize(vertex_count);
		for (size_t i = 0; i < vertex_count; ++i) source[i] = static_cast<uint32_t>(i);
	}

	std::vector<uint32_t> out;
	const auto emit = [&](const uint32_t a, const uint32_t b, const uint32_t c) {
		if (a >= vertex_count || b >= vertex_count || c >= vertex_count) return; // a malformed file
		out.insert(out.end(), {a, b, c});
	};
	const size_t n = source.size();
	if (prim.type == cgltf_primitive_type_triangles) {
		for (size_t i = 0; i + 2 < n; i += 3) emit(source[i], source[i + 1], source[i + 2]);
	}
	else if (prim.type == cgltf_primitive_type_triangle_strip) {
		// Every other triangle swaps its first two vertices to keep the winding.
		for (size_t i = 0; i + 2 < n; ++i) {
			if (i % 2 == 0) {
				emit(source[i], source[i + 1], source[i + 2]);
			}
			else {
				emit(source[i + 1], source[i], source[i + 2]);
			}
		}
	}
	else if (prim.type == cgltf_primitive_type_triangle_fan) {
		for (size_t i = 1; i + 1 < n; ++i) emit(source[0], source[i], source[i + 1]);
	}
	return out;
}

// Each vertex's normal as the normalized sum of its triangles' normals (area weighted), for a primitive with none.
std::vector<glm::vec3> SmoothNormals(const std::vector<glm::vec3>& positions, const std::vector<uint32_t>& triangles) {
	std::vector<glm::vec3> normals(positions.size(), glm::vec3{0.0F});
	for (size_t i = 0; i + 2 < triangles.size(); i += 3) {
		const glm::vec3& a = positions[triangles[i]];
		const glm::vec3 face = glm::cross(positions[triangles[i + 1]] - a, positions[triangles[i + 2]] - a);
		for (size_t k = 0; k < 3; ++k) normals[triangles[i + k]] += face;
	}
	for (glm::vec3& n : normals) {
		const float length = glm::length(n);
		n = length > 0.0F ? n / length : glm::vec3{0.0F, 1.0F, 0.0F};
	}
	return normals;
}

// Appends one primitive's values of a stream shared by every part. A stream stays empty until some primitive has it;
// from then on, vertices without it (earlier or later) get `fallback`. PadStream fills the tail once every part is in.
template<typename T>
void AppendStream(
	std::vector<T>& stream,
	const size_t base,
	const std::vector<T>& values,
	const size_t count,
	T fallback
) {
	if (values.empty() && stream.empty()) return;
	stream.resize(base, fallback);
	if (values.empty()) {
		stream.resize(base + count, fallback);
	}
	else {
		stream.insert(stream.end(), values.begin(), values.end());
	}
}

template<typename T>
void PadStream(std::vector<T>& stream, const size_t count, T fallback) {
	if (!stream.empty()) stream.resize(count, fallback);
}

constexpr glm::vec4 kWhite{1.0F};
constexpr glm::vec4 kNoTangent{0.0F}; // w = 0: the shader derives the tangent

std::vector<glm::vec4> ReadVec4s(const cgltf_accessor* accessor, const float fourth) {
	if (accessor == nullptr) return {};
	const std::vector<float> raw = Floats(*accessor);
	const size_t components = cgltf_num_components(accessor->type);
	if (raw.empty() || components < 3) return {};
	std::vector<glm::vec4> out(accessor->count);
	for (size_t v = 0; v < accessor->count; ++v) {
		const float* p = &raw[v * components];
		out[v] = {p[0], p[1], p[2], components == 4 ? p[3] : fourth};
	}
	return out;
}

// Reads one primitive of a node into `model`, as one more part. `world` is the node's transform, baked into positions,
// normals and tangents (the identity for a skinned node).
void AppendPrimitive(
	const cgltf_data& data,
	const cgltf_primitive& prim,
	const glm::mat4& world,
	ImportedModel& model,
	std::set<std::string>& warned
) {
	const auto warn_once = [&](const std::string& line) {
		if (warned.insert(line).second) model.warnings.push_back(line);
	};
	if (prim.type != cgltf_primitive_type_triangles
		&& prim.type != cgltf_primitive_type_triangle_strip
		&& prim.type != cgltf_primitive_type_triangle_fan) {
		warn_once("points and lines are ignored");
		return;
	}
	if (prim.targets_count > 0) warn_once("morph targets are ignored");
	if (FindAttribute(prim, cgltf_attribute_type_texcoord, 1) != nullptr) warn_once("TEXCOORD_1 is ignored");

	const cgltf_accessor* position_accessor = FindAttribute(prim, cgltf_attribute_type_position);
	if (position_accessor == nullptr || position_accessor->count == 0) {
		warn_once("a primitive with no positions is ignored");
		return;
	}
	const size_t count = position_accessor->count;
	const std::vector<float> raw_positions = Floats(*position_accessor);
	if (raw_positions.size() != count * 3) {
		warn_once("a primitive whose positions can't be read is ignored");
		return;
	}

	std::vector<glm::vec3> positions(count);
	for (size_t v = 0; v < count; ++v) {
		positions[v] = glm::vec3(
			world * glm::vec4(raw_positions[v * 3], raw_positions[v * 3 + 1], raw_positions[v * 3 + 2], 1.0F)
		);
	}
	std::vector<uint32_t> triangles = TriangleList(prim, count);
	// A mirroring transform turns the faces inside out; swapping two corners keeps them facing out, as glTF requires.
	if (glm::determinant(glm::mat3(world)) < 0.0F) {
		for (size_t i = 0; i + 2 < triangles.size(); i += 3) std::swap(triangles[i + 1], triangles[i + 2]);
	}

	const glm::mat3 normal_matrix = glm::transpose(glm::inverse(glm::mat3(world)));
	std::vector<glm::vec3> normals;
	if (const cgltf_accessor* accessor = FindAttribute(prim, cgltf_attribute_type_normal)) {
		const std::vector<float> raw = Floats(*accessor);
		if (raw.size() == count * 3) {
			normals.resize(count);
			for (size_t v = 0; v < count; ++v) {
				normals[v] = glm::normalize(normal_matrix * glm::vec3(raw[v * 3], raw[v * 3 + 1], raw[v * 3 + 2]));
			}
		}
	}
	if (normals.empty()) normals = SmoothNormals(positions, triangles); // already in the model's frame

	std::vector<glm::vec2> uv0;
	if (const cgltf_accessor* accessor = FindAttribute(prim, cgltf_attribute_type_texcoord)) {
		const std::vector<float> raw = Floats(*accessor);
		if (raw.size() == count * 2) {
			uv0.resize(count);
			for (size_t v = 0; v < count; ++v) uv0[v] = {raw[v * 2], raw[v * 2 + 1]};
		}
	}

	// glTF's are linear, the engine's vertex colors sRGB-encoded.
	std::vector<glm::vec4> colors = ReadVec4s(FindAttribute(prim, cgltf_attribute_type_color), 1.0F);
	for (glm::vec4& c : colors) {
		c = {core::LinearToSrgb(c.r), core::LinearToSrgb(c.g), core::LinearToSrgb(c.b), c.a};
	}
	std::vector<glm::vec4> tangents = ReadVec4s(FindAttribute(prim, cgltf_attribute_type_tangent), 1.0F);
	for (glm::vec4& t : tangents) {
		const glm::vec3 xyz = glm::mat3(world) * glm::vec3(t);
		const float length = glm::length(xyz);
		// Mirrored, the cross product the bitangent is made from turns around.
		const float sign = glm::determinant(glm::mat3(world)) < 0.0F ? -t.w : t.w;
		t = glm::vec4(length > 0.0F ? xyz / length : glm::vec3{1.0F, 0.0F, 0.0F}, sign);
	}
	const std::vector<glm::vec4> weights = ReadVec4s(FindAttribute(prim, cgltf_attribute_type_weights), 0.0F);
	std::vector<glm::u16vec4> joints;
	if (const cgltf_accessor* accessor = FindAttribute(prim, cgltf_attribute_type_joints); accessor != nullptr) {
		joints.resize(count);
		for (size_t v = 0; v < count; ++v) {
			cgltf_uint j[4] = {0, 0, 0, 0};
			cgltf_accessor_read_uint(accessor, v, j, 4);
			joints[v] = {j[0], j[1], j[2], j[3]};
		}
	}

	MeshAsset& mesh = model.mesh;
	const size_t base = mesh.positions.size();
	mesh.positions.insert(mesh.positions.end(), positions.begin(), positions.end());
	AppendStream(mesh.normals, base, normals, count, glm::vec3{0.0F, 1.0F, 0.0F});
	AppendStream(mesh.uv0, base, uv0, count, glm::vec2{0.0F});
	AppendStream(mesh.colors, base, colors, count, kWhite);
	AppendStream(mesh.joints, base, joints, count, glm::u16vec4{0});
	AppendStream(mesh.weights, base, weights, count, glm::vec4{0.0F});
	AppendStream(mesh.tangents, base, tangents, count, kNoTangent);

	MeshPart part{
		.first_index = static_cast<uint32_t>(mesh.indices.size()),
		.index_count = static_cast<uint32_t>(triangles.size()),
	};
	for (const uint32_t index : triangles) mesh.indices.push_back(static_cast<uint32_t>(base) + index);
	part.bounds = MeshBounds::Around(positions);
	model.parts.parts.push_back(part);
	model.part_materials.push_back(
		prim.material != nullptr ? static_cast<int>(cgltf_material_index(&data, prim.material)) : -1
	);
}

JointTransform LocalTransformOf(const cgltf_node& node) {
	if (node.has_matrix) {
		glm::vec3 skew;
		glm::vec4 perspective;
		JointTransform t;
		glm::decompose(glm::make_mat4(node.matrix), t.scale, t.rotation, t.translation, skew, perspective);
		return t;
	}
	return {
		.translation = glm::make_vec3(node.translation),
		.rotation = glm::quat(node.rotation[3], node.rotation[0], node.rotation[1], node.rotation[2]),
		.scale = glm::make_vec3(node.scale),
	};
}

glm::mat4 WorldTransformOf(const cgltf_node& node) {
	float matrix[16];
	cgltf_node_transform_world(&node, matrix);
	return glm::make_mat4(matrix);
}

MeshSkin ReadSkin(const cgltf_skin& skin, std::vector<std::string>& warnings) {
	MeshSkin out;
	const size_t count = skin.joints_count;
	std::unordered_map<const cgltf_node*, int> index_of;
	for (size_t j = 0; j < count; ++j) index_of[skin.joints[j]] = static_cast<int>(j);

	bool warned_root = false;
	for (size_t j = 0; j < count; ++j) {
		const cgltf_node& node = *skin.joints[j];
		out.joint_names.emplace_back(node.name != nullptr ? node.name : "");
		const auto parent = node.parent != nullptr ? index_of.find(node.parent) : index_of.end();
		out.parents.push_back(parent != index_of.end() ? parent->second : -1);
		if (parent == index_of.end()
			&& node.parent != nullptr
			&& !warned_root
			&& WorldTransformOf(*node.parent) != glm::mat4{1.0F}) {
			warnings.emplace_back("a root joint's non-joint ancestors move it, which is ignored");
			warned_root = true;
		}
		out.rest_pose.push_back(LocalTransformOf(node));
	}

	out.inverse_binds.assign(count, glm::mat4{1.0F});
	if (skin.inverse_bind_matrices != nullptr) {
		const std::vector<float> raw = Floats(*skin.inverse_bind_matrices);
		for (size_t j = 0; j < count && (j + 1) * 16 <= raw.size(); ++j) {
			out.inverse_binds[j] = glm::make_mat4(&raw[j * 16]);
		}
	}
	out.joint_radii.assign(count, 0.0F);
	return out;
}

// Each joint's radius: the farthest vertex weighted on it, in the joint's bind space.
void MeasureJointRadii(const MeshAsset& mesh, MeshSkin& skin) {
	if (mesh.joints.empty() || mesh.weights.empty()) return;
	for (size_t v = 0; v < mesh.positions.size(); ++v) {
		const glm::vec4 position{mesh.positions[v], 1.0F};
		for (int k = 0; k < 4; ++k) {
			const size_t joint = mesh.joints[v][k];
			if (mesh.weights[v][k] <= 0.0F || joint >= skin.joint_radii.size()) continue;
			const float distance = glm::length(glm::vec3(skin.inverse_binds[joint] * position));
			skin.joint_radii[joint] = std::max(skin.joint_radii[joint], distance);
		}
	}
}

// The folder `path` is in, with a trailing separator; empty for a bare file name.
std::string FolderOf(const std::string& path) {
	const auto slash = path.find_last_of("/\\");
	return slash == std::string::npos ? std::string{} : path.substr(0, slash + 1);
}

ImportedImage ReadImage(const cgltf_image& image, const std::string& folder) {
	ImportedImage out;
	if (image.buffer_view != nullptr) {
		const auto* bytes = cgltf_buffer_view_data(image.buffer_view);
		if (bytes != nullptr) out.bytes.assign(bytes, bytes + image.buffer_view->size);
		return out;
	}
	if (image.uri == nullptr) return out;
	const std::string_view uri = image.uri;
	if (uri.starts_with("data:")) {
		const auto comma = uri.find(";base64,");
		if (comma == std::string_view::npos) return out;
		const std::string_view base64 = uri.substr(comma + 8);
		const size_t padding = base64.ends_with("==") ? 2 : base64.ends_with('=') ? 1 : 0;
		const size_t size = base64.size() / 4 * 3 - padding;
		constexpr cgltf_options options{};
		void* decoded = nullptr;
		if (cgltf_load_buffer_base64(&options, size, base64.data(), &decoded) == cgltf_result_success) {
			const auto* begin = static_cast<const uint8_t*>(decoded);
			out.bytes.assign(begin, begin + size);
			std::free(decoded); // cgltf's default allocator is malloc
		}
		return out;
	}
	std::string decoded{uri};
	decoded.resize(cgltf_decode_uri(decoded.data()));
	out.path = folder + decoded;
	return out;
}

int ImageOf(
	const cgltf_data& data,
	const cgltf_texture_view& view,
	ImportedModel& model,
	std::set<std::string>& warned
) {
	if (view.texture == nullptr || view.texture->image == nullptr) return -1;
	if (view.texcoord != 0 && warned.insert("TEXCOORD_1").second) {
		model.warnings.emplace_back("a texture read through TEXCOORD_1 is read through TEXCOORD_0");
	}
	return static_cast<int>(cgltf_image_index(&data, view.texture->image));
}

void ReadMaterials(const cgltf_data& data, ImportedModel& model, std::set<std::string>& warned) {
	std::set<std::string> names;
	for (cgltf_size i = 0; i < data.materials_count; ++i) {
		const cgltf_material& source = data.materials[i];
		ImportedMaterial m;
		m.name = source.name != nullptr && source.name[0] != '\0' ? source.name : std::to_string(i);
		if (!names.insert(m.name).second) {
			model.warnings.push_back(
				"material " + std::to_string(i) + " repeats the name '" + m.name + "'; it is named by its index"
			);
			m.name = std::to_string(i);
			names.insert(m.name);
		}
		if (source.has_pbr_metallic_roughness) {
			const cgltf_pbr_metallic_roughness& pbr = source.pbr_metallic_roughness;
			m.base_color = glm::make_vec4(pbr.base_color_factor);
			m.metallic = pbr.metallic_factor;
			m.roughness = pbr.roughness_factor;
			m.base_color_image = ImageOf(data, pbr.base_color_texture, model, warned);
			m.metallic_roughness_image = ImageOf(data, pbr.metallic_roughness_texture, model, warned);
		}
		m.emissive = glm::make_vec3(source.emissive_factor);
		if (source.has_emissive_strength) m.emissive_strength = source.emissive_strength.emissive_strength;
		m.normal_image = ImageOf(data, source.normal_texture, model, warned);
		m.occlusion_image = ImageOf(data, source.occlusion_texture, model, warned);
		// cgltf's scale is the strength of an occlusion texture, and 0 where the material has no such texture.
		if (source.normal_texture.texture != nullptr) m.normal_scale = source.normal_texture.scale;
		if (source.occlusion_texture.texture != nullptr) m.occlusion_strength = source.occlusion_texture.scale;
		m.emissive_image = ImageOf(data, source.emissive_texture, model, warned);
		m.alpha_mode = source.alpha_mode == cgltf_alpha_mode_mask    ? AlphaMode::Mask
					   : source.alpha_mode == cgltf_alpha_mode_blend ? AlphaMode::Blend
																	 : AlphaMode::Opaque;
		m.alpha_cutoff = source.alpha_cutoff;
		m.double_sided = source.double_sided != 0;
		model.materials.push_back(std::move(m));
	}
}

std::optional<ChannelPath> PathOf(const cgltf_animation_path_type type) {
	switch (type) {
	case cgltf_animation_path_type_translation: return ChannelPath::Translation;
	case cgltf_animation_path_type_rotation: return ChannelPath::Rotation;
	case cgltf_animation_path_type_scale: return ChannelPath::Scale;
	default: return std::nullopt;
	}
}

Interpolation InterpolationOf(const cgltf_interpolation_type type) {
	switch (type) {
	case cgltf_interpolation_type_step: return Interpolation::Step;
	case cgltf_interpolation_type_cubic_spline: return Interpolation::CubicSpline;
	default: return Interpolation::Linear;
	}
}

// The vertices one node's primitives added to the mesh: `count` of them from `first`.
struct NodeVertices {
	const cgltf_node* node{nullptr};
	size_t first{0};
	size_t count{0};
};

// The skin an animated file without one is posed with (#149 section 7, rigid animation): an identity root joint, left
// unnamed so no clip drives it, then a joint for every node an animation channel moves and every ancestor of one (so a
// static parent's transform still carries its animated child), in file order, each named after its node so clips bind
// to it. Each vertex weighs 1.0 on the joint of its node's nearest jointed ancestor (the node itself included), else on
// the root. The vertices stay where the bind pose put them (baked), so a joint's inverse bind is the inverse of its
// node's world transform. Fills `mesh`'s joints and weights streams to match. Null (and `mesh` untouched) for a file no
// channel animates.
std::optional<MeshSkin> RigidSkin(const cgltf_data& data, const std::vector<NodeVertices>& nodes, MeshAsset& mesh) {
	std::set<const cgltf_node*> jointed;
	for (cgltf_size a = 0; a < data.animations_count; ++a) {
		const cgltf_animation& animation = data.animations[a];
		for (cgltf_size c = 0; c < animation.channels_count; ++c) {
			const cgltf_animation_channel& channel = animation.channels[c];
			if (!PathOf(channel.target_path)) continue; // morph target weights move no node
			for (const cgltf_node* node = channel.target_node; node != nullptr; node = node->parent) {
				jointed.insert(node);
			}
		}
	}
	if (jointed.empty()) return std::nullopt;

	MeshSkin skin;
	skin.joint_names.emplace_back();
	skin.parents.push_back(-1);
	skin.rest_pose.emplace_back();
	skin.inverse_binds.emplace_back(1.0F);
	// Indices first: glTF may list a child before its parent.
	std::unordered_map<const cgltf_node*, int> index_of;
	for (cgltf_size n = 0; n < data.nodes_count; ++n) {
		if (jointed.contains(&data.nodes[n])) index_of[&data.nodes[n]] = static_cast<int>(index_of.size()) + 1;
	}
	for (cgltf_size n = 0; n < data.nodes_count; ++n) {
		const cgltf_node& node = data.nodes[n];
		if (!jointed.contains(&node)) continue;
		skin.joint_names.emplace_back(node.name != nullptr ? node.name : "");
		skin.parents.push_back(node.parent != nullptr ? index_of.at(node.parent) : 0); // an ancestor is jointed too
		skin.rest_pose.push_back(LocalTransformOf(node));
		skin.inverse_binds.push_back(glm::inverse(WorldTransformOf(node)));
	}
	skin.joint_radii.assign(skin.joint_names.size(), 0.0F);

	// No primitive had joints or weights (the file has no skin), so both streams are still empty.
	mesh.joints.assign(mesh.positions.size(), glm::u16vec4{0});
	mesh.weights.assign(mesh.positions.size(), glm::vec4{1.0F, 0.0F, 0.0F, 0.0F});
	for (const NodeVertices& range : nodes) {
		int joint = 0;
		for (const cgltf_node* node = range.node; node != nullptr && joint == 0; node = node->parent) {
			if (const auto it = index_of.find(node); it != index_of.end()) joint = it->second;
		}
		for (size_t v = range.first; v < range.first + range.count; ++v) {
			mesh.joints[v] = {static_cast<uint16_t>(joint), 0, 0, 0};
			mesh.weights[v] = {1.0F, 0.0F, 0.0F, 0.0F};
		}
	}
	return skin;
}

} // namespace

std::expected<ImportedModel, std::string> ImportGltfModel(const std::string& path) {
	ImportedModel model;
	auto opened = Open(path, model.warnings);
	if (!opened) return std::unexpected(std::move(opened.error()));
	const cgltf_data& data = **opened;

	std::set<std::string> warned;
	const cgltf_skin* skin = data.skins_count > 0 ? &data.skins[0] : nullptr;
	if (data.skins_count > 1) model.warnings.emplace_back("only the first skin is read");
	std::vector<NodeVertices> node_vertices; // for a rigid skin
	// Triangle lists first (nodes in file order, then each node's primitives), then strips and fans: the order part
	// indices name sub-meshes in (assets::MeshParts).
	for (const bool lists : {true, false}) {
		for (cgltf_size n = 0; n < data.nodes_count; ++n) {
			const cgltf_node& node = data.nodes[n];
			if (node.mesh == nullptr) continue;
			// glTF ignores a skinned node's own transform: its vertices are in bind space.
			const glm::mat4 world = node.skin != nullptr ? glm::mat4{1.0F} : WorldTransformOf(node);
			for (cgltf_size p = 0; p < node.mesh->primitives_count; ++p) {
				const cgltf_primitive& prim = node.mesh->primitives[p];
				if ((prim.type == cgltf_primitive_type_triangles) != lists) continue;
				const size_t first = model.mesh.positions.size();
				AppendPrimitive(data, prim, world, model, warned);
				node_vertices.push_back({.node = &node, .first = first, .count = model.mesh.positions.size() - first});
			}
		}
	}
	MeshAsset& mesh = model.mesh;
	const size_t count = mesh.positions.size();
	PadStream(mesh.normals, count, glm::vec3{0.0F, 1.0F, 0.0F});
	PadStream(mesh.uv0, count, glm::vec2{0.0F});
	PadStream(mesh.colors, count, kWhite);
	PadStream(mesh.joints, count, glm::u16vec4{0});
	PadStream(mesh.weights, count, glm::vec4{0.0F});
	PadStream(mesh.tangents, count, kNoTangent);
	if (skin != nullptr) {
		mesh.skin = ReadSkin(*skin, model.warnings);
	}
	else {
		mesh.skin = RigidSkin(data, node_vertices, mesh);
	}
	if (mesh.skin) {
		MeasureJointRadii(mesh, *mesh.skin);
	}

	ReadMaterials(data, model, warned);
	const std::string folder = FolderOf(path);
	for (cgltf_size i = 0; i < data.images_count; ++i) model.images.push_back(ReadImage(data.images[i], folder));
	return model;
}

std::expected<ImportedClips, std::string> ImportGltfClips(const std::string& path) {
	ImportedClips out;
	auto opened = Open(path, out.warnings);
	if (!opened) return std::unexpected(std::move(opened.error()));
	const cgltf_data& data = **opened;

	bool warned_weights = false;
	bool warned_unnamed = false;
	for (cgltf_size a = 0; a < data.animations_count; ++a) {
		const cgltf_animation& animation = data.animations[a];
		AnimationClip clip{.name = animation.name != nullptr ? animation.name : ""};
		for (cgltf_size c = 0; c < animation.channels_count; ++c) {
			const cgltf_animation_channel& source = animation.channels[c];
			const std::optional<ChannelPath> channel_path = PathOf(source.target_path);
			if (!channel_path) {
				if (!warned_weights) out.warnings.emplace_back("morph target weight channels are ignored");
				warned_weights = true;
				continue;
			}
			if (source.sampler == nullptr || source.target_node == nullptr) continue;
			AnimationChannel channel{
				.joint = source.target_node->name != nullptr ? source.target_node->name : "",
				.path = *channel_path,
				.interpolation = InterpolationOf(source.sampler->interpolation),
				.times = Floats(*source.sampler->input),
			};
			if (channel.joint.empty() && !warned_unnamed) {
				out.warnings.emplace_back("a channel targets a node with no name, which no joint binds to");
				warned_unnamed = true;
			}
			const cgltf_accessor& output = *source.sampler->output;
			const std::vector<float> raw = Floats(output);
			const size_t components = cgltf_num_components(output.type);
			channel.values.resize(output.count, glm::vec4{0.0F});
			const bool readable = components >= 3 && raw.size() == output.count * components;
			for (size_t v = 0; readable && v < output.count; ++v) {
				const float* p = &raw[v * components];
				channel.values[v] = {p[0], p[1], p[2], components == 4 ? p[3] : 0.0F};
			}
			if (!channel.times.empty()) clip.duration = std::max(clip.duration, channel.times.back());
			clip.channels.push_back(std::move(channel));
		}
		out.clips.push_back(std::move(clip));
	}
	return out;
}

} // namespace engine::assets
