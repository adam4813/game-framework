#pragma once

#include <array>
#include <cstdint>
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

// A mesh Asset on the GPU, in the one rigid vertex layout (gfx::kVertexStreamCount streams: position, normal, uv0,
// color0 as unorm8x4) with 32-bit indices, and its parts in MeshParts order. No buffers for a mesh with no triangles
// (a model file that failed to load): its parts then draw nothing.
struct GpuMesh {
	std::array<wgpu::Buffer, gfx::kVertexStreamCount> streams;
	wgpu::Buffer indices;
	std::vector<GpuMeshPart> parts;
};

// Uploads mesh Asset `asset`: a model file's MeshAsset (its skinned parts in their bind pose until skinning comes), or a
// runtime mesh's MeshData, whose normals are the average of each vertex's triangle normals. A runtime mesh's new
// version is uploaded afresh the same way.
[[nodiscard]] GpuMesh UploadMesh(const gfx::Gpu& gpu, const FrameAsset& asset);

} // namespace engine::render
