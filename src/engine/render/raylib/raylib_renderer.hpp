#pragma once

#include <cstdint>
#include <memory>
#include <unordered_set>
#include <vector>

#include <flecs.h>
#include <glm/glm.hpp>

#include "engine/assets/assets.hpp"
#include "engine/core/core.hpp"
#include "engine/render/asset_cache.hpp"
#include "engine/render/render_batch.hpp"
#include "engine/render/render_passes.hpp"
#include "engine/render/renderer.hpp"
#include "raylib_imgui.hpp"

namespace engine::render {

class RaylibGpu;

// The Renderer on raylib (ADR 0010): draws each RenderFrame into the RaylibWindow's Canvas with raylib's rlgl, and
// keeps the GPU copies of the frame's Assets. Its RaylibGpu holds the raylib resources, so raylib headers stay out of
// this one. Construct it once the window is open (it needs the GL context) and destroy it before the window closes. One
// per process: raylib has one GL context.
class RaylibRenderer final : public Renderer {
public:
	RaylibRenderer();
	~RaylibRenderer() override;
	RaylibRenderer(const RaylibRenderer&) = delete;
	RaylibRenderer& operator=(const RaylibRenderer&) = delete;

	void Render(const RenderFrame& frame) override;
	[[nodiscard]] const RenderStats& Stats() const override { return stats_; }

private:
	// What the Renderer keeps per Asset. Handles index the RaylibGpu's resource tables; -1 is none.
	struct TextureEntry {
		int handle{-1}; // -1 for an image whose file failed to load: drawn untextured
		int width{0};
		int height{0};
		assets::TextureSampler sampler{};
	};
	struct MeshEntry {
		int model{-1};   // a model file, loaded by its path
		int runtime{-1}; // a runtime mesh, uploaded from its MeshData
	};

	void SyncAssets(const RenderFrame& frame);
	void Draw3D(const RenderFrame& frame, const View& view);
	void ApplyLighting(const RenderFrame& frame, const View& view);
	void DrawDirect(const RenderFrame& frame, uint32_t item);
	void DrawBatch(const RenderFrame& frame);
	void DrawCanvas(const RenderFrame& frame) const;
	[[nodiscard]] DrawMaterial MaterialOf(const RenderFrame& frame, const DrawItem& item) const;

	std::unique_ptr<RaylibGpu> gpu_; // first, so it outlives the caches that unload into it
	AssetCache<TextureEntry> textures_;
	AssetCache<MeshEntry> meshes_;
	AssetCache<int> animationSets_;
	AssetCache<int> fonts_;
#ifdef ENGINE_DEBUG_UI
	RaylibImGui debug_ui_;
#endif

	DrawPasses passes_;
	std::vector<RenderCommand> commands_; // the batch, rebuilt each Frame
	std::vector<uint32_t> order_;         // scratch for GroupRenderCommands
	std::vector<glm::mat4> transforms_;   // scratch: one instanced group's transforms
	std::vector<core::Rgba> tints_;       // scratch: one instanced group's tints
	RenderStats stats_;
	// The model whose bones were last posed, and for which skins entry, so one entity's parts pose it once.
	int posedModel_{-1};
	uint32_t posedSkin_{kNoExtra};
	std::unordered_set<flecs::entity_t> reportedSkins_; // mesh Assets logged as drawing in bind pose
	// Which light budgets have been logged as exceeded, so each is logged once; armed again when the Frame holds too
	// few lights to exceed it.
	bool warnedVisible_{false};
	bool warnedCluster_{false};
};

} // namespace engine::render
