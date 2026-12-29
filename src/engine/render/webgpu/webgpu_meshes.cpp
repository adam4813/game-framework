#include "webgpu_meshes.hpp"

#include <algorithm>
#include <cmath>

#include <glm/gtc/packing.hpp>

namespace engine::render {

namespace {

constexpr uint32_t kOpaqueWhite = 0xFFFFFFFFU;

// An RGBA color (0..1) packed as unorm8x4: r in the lowest byte.
uint32_t Pack(const glm::vec4& color) {
	const auto byte = [](const float channel) {
		return static_cast<uint32_t>(std::lround(std::clamp(channel, 0.0F, 1.0F) * core::kRgbaChannelMax));
	};
	return byte(color.r) | (byte(color.g) << 8U) | (byte(color.b) << 16U) | (byte(color.a) << 24U);
}

// The vertex streams and indices of one mesh, on the CPU, every stream one entry per position.
struct MeshStreams {
	std::vector<glm::vec3> positions;
	std::vector<glm::vec3> normals;
	std::vector<glm::vec2> uvs;
	std::vector<uint32_t> colors;
	std::vector<uint64_t> tangents;
	std::vector<uint32_t> indices;
};

// A stream of `count` entries: `source` where it has them, `fill` past its end.
template<typename T>
std::vector<T> Filled(const std::vector<T>& source, const size_t count, const T fill) {
	std::vector<T> out(count, fill);
	std::copy_n(source.begin(), std::min(source.size(), count), out.begin());
	return out;
}

std::vector<uint32_t> PackedColors(const std::vector<glm::vec4>& colors, const size_t count) {
	std::vector<uint32_t> out(count, kOpaqueWhite);
	for (size_t i = 0; i < std::min(colors.size(), count); ++i) {
		out[i] = Pack(colors[i]);
	}
	return out;
}

// Each vertex's normal as the average of its triangles' (area-weighted), +Y for a vertex no triangle uses.
std::vector<glm::vec3> AveragedNormals(const std::vector<glm::vec3>& positions, const std::vector<uint32_t>& indices) {
	std::vector<glm::vec3> normals(positions.size(), glm::vec3(0.0F));
	for (size_t i = 0; i + 2 < indices.size(); i += 3) {
		const uint32_t a = indices[i];
		const uint32_t b = indices[i + 1];
		const uint32_t c = indices[i + 2];
		if (a >= positions.size() || b >= positions.size() || c >= positions.size()) continue;
		const glm::vec3 face = glm::cross(positions[b] - positions[a], positions[c] - positions[a]);
		normals[a] += face;
		normals[b] += face;
		normals[c] += face;
	}
	for (glm::vec3& normal : normals) {
		const float length = glm::length(normal);
		normal = length > 0.0F ? normal / length : glm::vec3(0.0F, 1.0F, 0.0F);
	}
	return normals;
}

// `count` tangents as snorm16x4, 0 (none) past the end of `tangents`.
std::vector<uint64_t> PackedTangents(const std::vector<glm::vec4>& tangents, const size_t count) {
	std::vector<uint64_t> out(count, 0);
	for (size_t i = 0; i < std::min(tangents.size(), count); ++i) {
		out[i] = glm::packSnorm4x16(tangents[i]);
	}
	return out;
}

MeshStreams StreamsOf(const FrameAsset& asset) {
	MeshStreams out;
	if (asset.model != nullptr) {
		const assets::MeshAsset& mesh = *asset.model;
		const size_t count = mesh.positions.size();
		out.positions = mesh.positions;
		out.normals = mesh.normals.size() == count ? mesh.normals : AveragedNormals(mesh.positions, mesh.indices);
		out.uvs = Filled(mesh.uv0, count, glm::vec2(0.0F));
		out.colors = PackedColors(mesh.colors, count);
		out.tangents = PackedTangents(mesh.skin ? std::vector<glm::vec4>{} : mesh.tangents, count);
		out.indices = mesh.indices;
	}
	else if (asset.data != nullptr) {
		const auto& mesh = *static_cast<const assets::MeshData*>(asset.data);
		const size_t count = mesh.positions.size();
		out.positions = mesh.positions;
		out.normals = AveragedNormals(mesh.positions, mesh.indices);
		out.uvs = Filled(mesh.uvs, count, glm::vec2(0.0F));
		out.colors = PackedColors(mesh.colors, count);
		out.tangents = PackedTangents({}, count);
		out.indices = mesh.indices;
	}
	return out;
}

template<typename T>
wgpu::Buffer Upload(const gfx::Gpu& gpu, const std::vector<T>& data, const wgpu::BufferUsage usage) {
	const wgpu::BufferDescriptor descriptor{
		.usage = usage | wgpu::BufferUsage::CopyDst,
		.size = data.size() * sizeof(T)
	};
	const wgpu::Buffer buffer = gpu.device.CreateBuffer(&descriptor);
	gpu.queue.WriteBuffer(buffer, 0, data.data(), data.size() * sizeof(T));
	return buffer;
}

// The skin `asset`'s model is posed with, or null: none, or one the skinning pass can't read (no joints, or streams of
// another length than the positions).
const assets::MeshSkin* SkinOf(const FrameAsset& asset) {
	if (asset.model == nullptr || !asset.model->skin) return nullptr;
	const assets::MeshAsset& mesh = *asset.model;
	const size_t count = mesh.positions.size();
	const bool readable =
		!mesh.skin->inverse_binds.empty() && mesh.joints.size() == count && mesh.weights.size() == count;
	return readable ? &*mesh.skin : nullptr;
}

} // namespace

GpuMesh UploadMesh(const gfx::Gpu& gpu, const FrameAsset& asset) {
	GpuMesh mesh;
	const MeshStreams streams = StreamsOf(asset);
	if (streams.positions.empty() || streams.indices.empty()) return mesh;

	constexpr auto kVertex = wgpu::BufferUsage::Vertex;
	const assets::MeshSkin* skin = SkinOf(asset);
	// A skinned mesh's bind-pose positions and normals are what the skinning pass reads.
	const auto posed_from = skin != nullptr ? kVertex | wgpu::BufferUsage::Storage : kVertex;
	mesh.streams[0] = Upload(gpu, streams.positions, posed_from);
	mesh.streams[1] = Upload(gpu, streams.normals, posed_from);
	mesh.streams[2] = Upload(gpu, streams.uvs, kVertex);
	mesh.streams[3] = Upload(gpu, streams.colors, kVertex);
	mesh.streams[4] = Upload(gpu, streams.tangents, kVertex);
	mesh.indices = Upload(gpu, streams.indices, wgpu::BufferUsage::Index);
	const auto index_count = static_cast<uint32_t>(streams.indices.size());
	if (asset.parts != nullptr) {
		for (const assets::MeshPart& part : asset.parts->parts) {
			// A part past the index list (which the importer never makes) draws what of it is there.
			const uint32_t first = std::min(part.first_index, index_count);
			mesh.parts.push_back(
				{.first_index = first, .index_count = std::min(part.index_count, index_count - first)}
			);
		}
	}
	else {
		mesh.parts.push_back({.index_count = index_count});
	}
	if (skin != nullptr) {
		constexpr auto kStorage = wgpu::BufferUsage::Storage;
		mesh.skin = GpuSkin{
			.joints = Upload(gpu, asset.model->joints, kStorage),
			.weights = Upload(gpu, asset.model->weights, kStorage),
			.inverse_binds = Upload(gpu, skin->inverse_binds, kStorage),
			.vertex_count = static_cast<uint32_t>(streams.positions.size()),
			.joint_count = static_cast<uint32_t>(skin->inverse_binds.size()),
		};
	}
	return mesh;
}

} // namespace engine::render
