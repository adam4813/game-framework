#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include <webgpu/webgpu_cpp.h>

#include "engine/gfx/gfx.hpp"
#include "engine/render/render_frame.hpp"

namespace engine::render {

// One part of a GpuMesh: its run of the index buffer.
struct GpuMeshPart {
	uint32_t first_index{0};
	uint32_t index_count{0};
};

// What the skinning pass reads of a skinned mesh besides its position and normal streams, uploaded once with it: each
// vertex's four joint indices (u16, two to a u32) and weights (vec4f), and each joint's inverse bind matrix (mat4).
struct GpuSkin {
	wgpu::Buffer joints;
	wgpu::Buffer weights;
	wgpu::Buffer inverse_binds;
	uint32_t vertex_count{0};
	uint32_t joint_count{0};
};

// A mesh Asset on the GPU, in the one rigid vertex layout (gfx::kVertexStreamCount streams: position, normal, uv0,
// color0 as unorm8x4, tangent as snorm16x4) with 32-bit indices, and its parts in MeshParts order. No buffers for a mesh with no triangles
// (a model file that failed to load): its parts then draw nothing. A model file with a skin (its own or a generated
// rigid one) has `skin`, and its position and normal streams are storage buffers too, which the skinning pass reads. That pass poses no
// tangents, so such a mesh has none: its normal maps take the shader's derivatives instead.
struct GpuMesh {
	std::array<wgpu::Buffer, gfx::kVertexStreamCount> streams;
	wgpu::Buffer indices;
	std::vector<GpuMeshPart> parts;
	std::optional<GpuSkin> skin;
};

// Uploads mesh Asset `asset`: a model file's MeshAsset (in its bind pose; with a skin, what the skinning pass poses it
// from), or a runtime mesh's MeshData, whose normals are the average of each vertex's triangle normals. A runtime
// mesh's new version is uploaded afresh the same way.
[[nodiscard]] GpuMesh UploadMesh(const gfx::Gpu& gpu, const FrameAsset& asset);

} // namespace engine::render
