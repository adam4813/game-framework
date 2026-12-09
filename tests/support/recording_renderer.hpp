#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <flecs.h>
#include <glm/glm.hpp>

#include "engine/engine.hpp"
#include "engine/render/asset_cache.hpp"
#include "engine/render/render_passes.hpp"
#include "engine_world.hpp"

namespace test_support {

// A Renderer with no GPU, built from the CPU half every Renderer shares: it keeps an AssetCache per kind of Asset and
// splits each Frame with SplitDrawPasses from its first view, and records what a GPU Renderer would have uploaded,
// freed and drawn. Tests drive a world, hand its RenderFrame to Render, and read the record.
class RecordingRenderer final : public engine::render::Renderer {
public:
	using AssetType = engine::assets::AssetType;
	using FrameAsset = engine::render::FrameAsset;

	// One cached Asset: its id and how it was last uploaded.
	struct Gpu {
		flecs::entity_t id{0};
		engine::platform::TextureSampler sampler{};
		int width{0};
		int height{0};
	};

	// One item as it would be drawn: the frame's DrawItem and its material.
	struct Drawn {
		engine::render::DrawItem item;
		engine::render::RenderMaterial material;
	};

	// Every Asset id each kind uploaded, updated and freed, over every Render, in order.
	struct AssetLog {
		std::vector<flecs::entity_t> uploaded;
		std::vector<flecs::entity_t> updated;
		std::vector<flecs::entity_t> unloaded;
	};
	AssetLog textures;
	AssetLog meshes;
	AssetLog animationSets;
	AssetLog fonts;
	std::vector<engine::platform::TextureSampler> uploadedSamplers;

	// The last Render's passes, in draw order, and what it drew besides.
	std::vector<Drawn> direct;
	std::vector<Drawn> batched;
	std::vector<Drawn> translucent;
	std::vector<engine::render::Line3D> lines;
	std::vector<engine::ui::UIDrawCommand> canvas;
	bool drew3D{false};
	int renders{0};

	void Render(const engine::render::RenderFrame& frame) override {
		++renders;
		Sync(frame);
		direct.clear();
		batched.clear();
		translucent.clear();
		lines.clear();
		drew3D = !frame.views.empty();
		if (drew3D) {
			const engine::render::View& view = frame.views.front();
			engine::render::Frustum frustum;
			frustum.FromViewProj(view.proj * view.view);
			SplitDrawPasses(frame, frustum, engine::render::EyeOf(view).position, passes_);
			Record(frame, passes_.direct, direct);
			Record(frame, passes_.batched, batched);
			Record(frame, passes_.translucent, translucent);
			lines = frame.lines;
			stats_.culled = passes_.culled;
		}
		canvas = frame.canvas;
	}

	[[nodiscard]] const engine::render::RenderStats& Stats() const override { return stats_; }

	// What the cache holds for texture Asset `id`, or null.
	[[nodiscard]] const Gpu* Texture(const flecs::entity_t id) const { return textureCache_.Find(id); }

	// The Asset ids of every drawn item's albedo in `pass`, 0 for none.
	[[nodiscard]] static std::vector<flecs::entity_t> Albedos(const std::vector<Drawn>& pass) {
		std::vector<flecs::entity_t> ids;
		for (const Drawn& d : pass) {
			ids.push_back(d.material.albedo);
		}
		return ids;
	}

private:
	static void
	Record(const engine::render::RenderFrame& frame, const std::vector<uint32_t>& indices, std::vector<Drawn>& out) {
		for (const uint32_t i : indices) {
			const engine::render::DrawItem& item = frame.draws[i];
			out.push_back({.item = item, .material = frame.materials.at(item.material)});
		}
	}

	void SyncKind(
		engine::render::AssetCache<Gpu>& cache,
		const engine::render::RenderFrame& frame,
		const AssetType kind,
		AssetLog& log
	) {
		cache.Sync(
			frame.assets,
			kind,
			[&log](const FrameAsset& a) {
				log.uploaded.push_back(a.id);
				return Gpu{.id = a.id};
			},
			[&log](const FrameAsset& a, Gpu&) { log.updated.push_back(a.id); },
			[&log](const Gpu& g) { log.unloaded.push_back(g.id); }
		);
	}

	void Sync(const engine::render::RenderFrame& frame) {
		// As the RaylibRenderer does: a new size or sampler uploads the image afresh, new pixels rewrite it in place.
		textureCache_.Sync(
			frame.assets,
			AssetType::Texture,
			[this](const FrameAsset& a) { return UploadImage(a); },
			[this](const FrameAsset& a, Gpu& gpu) {
				const auto& image = *static_cast<const engine::assets::ImageData*>(a.data);
				if (gpu.sampler == image.sampler && gpu.width == image.width && gpu.height == image.height) {
					textures.updated.push_back(a.id);
					return;
				}
				textures.unloaded.push_back(a.id);
				gpu = UploadImage(a);
			},
			[this](const Gpu& g) { textures.unloaded.push_back(g.id); },
			[](const FrameAsset& a, const Gpu& gpu) {
				const auto& image = *static_cast<const engine::assets::ImageData*>(a.data);
				return gpu.sampler != image.sampler || gpu.width != image.width || gpu.height != image.height;
			}
		);
		SyncKind(meshCache_, frame, AssetType::Mesh, meshes);
		SyncKind(animationSetCache_, frame, AssetType::Animation, animationSets);
		SyncKind(fontCache_, frame, AssetType::Font, fonts);
	}

	Gpu UploadImage(const FrameAsset& a) {
		const auto& image = *static_cast<const engine::assets::ImageData*>(a.data);
		textures.uploaded.push_back(a.id);
		uploadedSamplers.push_back(image.sampler);
		return {.id = a.id, .sampler = image.sampler, .width = image.width, .height = image.height};
	}

	engine::render::AssetCache<Gpu> textureCache_;
	engine::render::AssetCache<Gpu> meshCache_;
	engine::render::AssetCache<Gpu> animationSetCache_;
	engine::render::AssetCache<Gpu> fontCache_;
	engine::render::DrawPasses passes_;
	engine::render::RenderStats stats_;
};

// A headless engine world whose Frames end in a RecordingRenderer's Render, as App::Tick ends them in the real one.
class RenderedWorld : public EngineWorld {
public:
	using EngineWorld::EngineWorld;

	// Runs `frames` Frames, each handed to the renderer once it has run.
	void Frame(const int frames = 1) {
		for (int frame = 0; frame < frames; ++frame) {
			Step();
			renderer.Render(World().get<engine::render::RenderFrame>());
		}
	}

	// A camera at z = 10 looking down -Z, so the Frame has a view.
	flecs::entity AddCamera() const {
		return World()
			.entity("Camera")
			.set<engine::spatial::Transform>({.position = {0, 0, 10}})
			.set<engine::render::Camera>({});
	}

	RecordingRenderer renderer;
};

} // namespace test_support
