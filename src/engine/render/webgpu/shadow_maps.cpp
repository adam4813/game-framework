#include "shadow_maps.hpp"

#include <algorithm>
#include <bit>
#include <chrono>

#include <glm/glm.hpp>

#include "engine/profiling/profiling.hpp"
#include "engine/render/render_passes.hpp"

namespace engine::render {

namespace {

// One shadow map, laid out as bindings.wgsl's ShadowMap.
struct ShadowMapData {
	glm::mat4 view_proj;
	float texel;
	float depth;
	glm::vec2 padding{0.0F};
	glm::vec4 tile{0.0F};
};
static_assert(sizeof(ShadowMapData) == 96);

wgpu::Buffer MakeLookups(const wgpu::Device& device, const size_t maps) {
	const wgpu::BufferDescriptor descriptor{
		.usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst,
		.size = std::bit_ceil(uint64_t{maps * sizeof(ShadowMapData)}),
	};
	return device.CreateBuffer(&descriptor);
}

wgpu::Texture MakeDepth(const wgpu::Device& device, const char* label, const uint32_t size, const uint32_t layers) {
	const wgpu::TextureDescriptor descriptor{
		.label = label,
		.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding,
		.size = {.width = size, .height = size, .depthOrArrayLayers = layers},
		.format = gfx::kDepthFormat,
	};
	return device.CreateTexture(&descriptor);
}

} // namespace

ShadowMaps::ShadowMaps(const gfx::Gpu& gpu, const std::filesystem::path& shader_dir) :
		gpu_(gpu), lookups_(MakeLookups(gpu.device, 1)), clear_(gpu, shader_dir) {}

void ShadowMaps::Clear() {
	maps_.clear();
	cascades_ = 0;
}

bool ShadowMaps::Prepare(
	const RenderFrame& frame,
	const View& view,
	const RenderLight& sun,
	const DrawTracker::MovesVertices& moves_vertices,
	RenderStats& stats
) {
	Clear();
	for (const ShadowView& cascade : SunShadowViews(frame, view, sun)) {
		maps_.push_back({.shadow = {.view = cascade}});
	}
	cascades_ = static_cast<uint32_t>(maps_.size());
	const std::vector<LocalShadow> tiles = LocalShadows(frame, view, atlas_);
	for (const LocalShadow& tile : tiles) {
		maps_.push_back({.shadow = tile, .drawn = false});
	}
	stats.shadow_views = static_cast<int>(maps_.size());
	if (maps_.empty()) return false; // the shaders skip the lookup

	bool remade = cascades_ > 0 && MakeCascades(frame.settings.shadow_map_size);
	remade = (!tiles.empty() && MakeAtlas(frame.settings.shadow_atlas_size)) || remade;
	remade = WriteLookups() || remade;

	// With no tile there is nothing to compare for. The atlas isn't drawn to either, so what the tracker saw last is
	// still what the tiles hold.
	if (tiles.empty()) return remade;
	profiling::Zone _zone{"Renderer::FindStaleTiles"};
	const auto start = std::chrono::steady_clock::now();
	if (!clear_.Ready()) tileCache_.Clear(); // only the whole atlas can be cleared
	const std::vector<uint32_t> stale = tileCache_.Stale(tiles, frame, tracker_.Diff(frame, moves_vertices));
	for (const uint32_t tile : stale) {
		maps_[cascades_ + tile].drawn = true;
	}
	stats.shadow_tiles_drawn = static_cast<int>(stale.size());
	stats.shadow_track_ms = MillisecondsSince(start);
	return remade;
}

bool ShadowMaps::MakeCascades(const uint32_t size) {
	if (layers_.size() == cascades_ && cascadeSize_ == size) return false;
	cascadeSize_ = size;
	const wgpu::Texture texture = MakeDepth(gpu_.device, "shadow cascades", size, cascades_);
	const wgpu::TextureViewDescriptor array{.dimension = wgpu::TextureViewDimension::e2DArray};
	cascadeArray_ = texture.CreateView(&array);
	layers_.clear();
	for (uint32_t layer = 0; layer < cascades_; ++layer) {
		const wgpu::TextureViewDescriptor one{
			.dimension = wgpu::TextureViewDimension::e2D,
			.baseArrayLayer = layer,
			.arrayLayerCount = 1,
		};
		layers_.push_back(texture.CreateView(&one));
	}
	return true;
}

bool ShadowMaps::MakeAtlas(const uint32_t size) {
	if (atlasSize_ == size) return false;
	atlasSize_ = size;
	atlasView_ = MakeDepth(gpu_.device, "shadow atlas", size, 1).CreateView();
	tileCache_.Clear();
	return true;
}

bool ShadowMaps::WriteLookups() {
	std::vector<ShadowMapData> data;
	for (const ShadowMap& map : maps_) {
		const auto& [light, tile, view] = map.shadow;
		data.push_back({
			.view_proj = view.view_proj,
			.texel = view.texel,
			.depth = view.depth,
			.tile = {tile.x, tile.y, tile.size, 0.0F},
		});
	}
	const uint64_t bytes = data.size() * sizeof(ShadowMapData);
	const bool grow = lookups_.GetSize() < bytes;
	if (grow) lookups_ = MakeLookups(gpu_.device, data.size());
	gpu_.queue.WriteBuffer(lookups_, 0, data.data(), bytes);
	return grow;
}

void ShadowMaps::Bind(const std::span<wgpu::BindGroupEntry> entries) const {
	if (cascadeArray_) entries[gfx::pass_binding::kShadowCascades].textureView = cascadeArray_;
	if (atlasView_) entries[gfx::pass_binding::kShadowAtlas].textureView = atlasView_;
	wgpu::BindGroupEntry& lookups = entries[gfx::pass_binding::kShadowMaps];
	lookups.buffer = lookups_;
	lookups.size = lookups_.GetSize();
}

glm::uvec2 ShadowMaps::MapsOf(const LightKey light) const {
	const auto is_its = [light](const ShadowMap& map) { return map.shadow.light == light; };
	const auto tiles = std::span(maps_).subspan(cascades_);
	return {
		cascades_ + static_cast<uint32_t>(std::ranges::find_if(tiles, is_its) - tiles.begin()),
		static_cast<uint32_t>(std::ranges::count_if(tiles, is_its)),
	};
}

void ShadowMaps::CollectCasters(
	const RenderFrame& frame,
	const std::function<void(ShadowMap& map, std::span<const uint32_t> casters)>& collect
) {
	casterViews_.clear();
	for (const ShadowMap& map : maps_) {
		if (map.drawn) casterViews_.push_back(map.shadow.view);
	}
	render::CollectCasters(frame, casterViews_, casters_);
	auto casters = casters_.cbegin();
	for (ShadowMap& map : maps_) {
		if (map.drawn) collect(map, *casters++);
	}
}

void ShadowMaps::Encode(
	const wgpu::CommandEncoder& encoder,
	gfx::GpuTimer& timer,
	const std::function<void(const wgpu::RenderPassEncoder& pass, ShadowMap& map, uint32_t index)>& draw
) {
	for (uint32_t i = 0; i < cascades_; ++i) {
		const wgpu::RenderPassDepthStencilAttachment depth{
			.view = layers_[i],
			.depthLoadOp = wgpu::LoadOp::Clear,
			.depthStoreOp = wgpu::StoreOp::Store,
			.depthClearValue = gfx::kDepthClear,
		};
		const wgpu::RenderPassDescriptor descriptor{
			.label = "sun shadows",
			.depthStencilAttachment = &depth,
			.timestampWrites = timer.TimePass("sun shadows", i, cascades_),
		};
		const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&descriptor);
		draw(pass, maps_[i], i);
		pass.End();
	}

	const auto tiles = std::span(maps_).subspan(cascades_);
	if (std::ranges::none_of(tiles, &ShadowMap::drawn)) return;
	const bool all = std::ranges::all_of(tiles, &ShadowMap::drawn);
	const wgpu::RenderPassDepthStencilAttachment depth{
		.view = atlasView_,
		.depthLoadOp = all ? wgpu::LoadOp::Clear : wgpu::LoadOp::Load,
		.depthStoreOp = wgpu::StoreOp::Store,
		.depthClearValue = gfx::kDepthClear,
	};
	const wgpu::RenderPassDescriptor descriptor{
		.label = "shadow atlas",
		.depthStencilAttachment = &depth,
		.timestampWrites = timer.TimePass("shadow atlas"),
	};
	const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&descriptor);
	for (uint32_t i = cascades_; i < maps_.size(); ++i) {
		if (!maps_[i].drawn) continue;
		const auto [x, y, size] = maps_[i].shadow.tile;
		const auto side = static_cast<float>(size);
		pass.SetViewport(static_cast<float>(x), static_cast<float>(y), side, side, 0.0F, 1.0F);
		pass.SetScissorRect(x, y, size, size);
		if (!all) clear_.Draw(pass);
		draw(pass, maps_[i], i);
	}
	pass.End();
}

void ShadowMaps::Submitted() {
	for (const ShadowMap& map : std::span(maps_).subspan(cascades_)) {
		if (map.drawn && map.whole) tileCache_.Drawn(map.shadow);
	}
}

} // namespace engine::render
