#pragma once

#include <cstdint>
#include <span>
#include <unordered_map>
#include <utility>

#include <flecs.h>

#include "render_frame.hpp"

namespace engine::render {

// A Renderer's GPU copies of one kind of Asset, keyed by Asset id (ADR 0012: the Renderer pulls). Each Frame, Sync diffs
// RenderFrame::assets against it: an Asset not seen before is uploaded, one whose version moved is updated, and one no
// longer listed is evicted. `Gpu` is whatever the Renderer keeps per Asset (a texture, a model handle). No GPU calls of
// its own, so the diff is tested without a GPU.
template<typename Gpu>
class AssetCache {
public:
	struct Entry {
		Gpu gpu{};
		uint32_t version{0};
		uint64_t seen{0}; // the Sync that last listed the Asset
	};

	// Diffs `assets` (those of `kind` only) against the cache:
	//   upload(const FrameAsset&) -> Gpu           for an Asset not cached yet;
	//   update(const FrameAsset&, Gpu&)            for a cached one whose version differs, or that `stale` says moved;
	//   unload(Gpu&)                               for a cached one `assets` no longer lists, which then leaves.
	// `stale(const FrameAsset&, const Gpu&) -> bool` catches a change that bumps no version (an image's sampler).
	template<typename Upload, typename Update, typename Unload, typename Stale>
	void Sync(
		const std::span<const FrameAsset> assets,
		const assets::AssetType kind,
		Upload&& upload,
		Update&& update,
		Unload&& unload,
		Stale&& stale
	) {
		++pass_;
		for (const FrameAsset& asset : assets) {
			if (asset.kind != kind) continue;
			auto [it, added] = entries_.try_emplace(asset.id);
			Entry& entry = it->second;
			entry.seen = pass_;
			if (added) {
				entry.version = asset.version;
				entry.gpu = upload(asset);
				continue;
			}
			if (entry.version == asset.version && !stale(asset, std::as_const(entry.gpu))) continue;
			entry.version = asset.version;
			update(asset, entry.gpu);
		}
		std::erase_if(entries_, [this, &unload](auto& kv) {
			if (kv.second.seen == pass_) return false;
			unload(kv.second.gpu);
			return true;
		});
	}

	// Sync for a kind whose every change bumps its version.
	template<typename Upload, typename Update, typename Unload>
	void Sync(
		const std::span<const FrameAsset> assets,
		const assets::AssetType kind,
		Upload&& upload,
		Update&& update,
		Unload&& unload
	) {
		Sync(assets, kind, upload, update, unload, [](const FrameAsset&, const Gpu&) { return false; });
	}

	// What the cache holds for Asset `id`, or null when it holds nothing for it.
	[[nodiscard]] const Gpu* Find(const flecs::entity_t id) const {
		const auto it = entries_.find(id);
		return it != entries_.end() ? &it->second.gpu : nullptr;
	}

	[[nodiscard]] Gpu* Find(const flecs::entity_t id) { return const_cast<Gpu*>(std::as_const(*this).Find(id)); }

	[[nodiscard]] size_t Size() const { return entries_.size(); }

	// Evicts everything, as when the Renderer shuts down.
	template<typename Unload>
	void Clear(Unload&& unload) {
		for (auto& [id, entry] : entries_) {
			unload(entry.gpu);
		}
		entries_.clear();
	}

private:
	std::unordered_map<flecs::entity_t, Entry> entries_;
	uint64_t pass_{0};
};

} // namespace engine::render
