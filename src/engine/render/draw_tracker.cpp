#include "draw_tracker.hpp"

#include <bit>
#include <span>
#include <utility>

#include "hash_mix.hpp"
#include "part_material.hpp"
#include "shadow_views.hpp"

namespace engine::render {

namespace {

void Stir(uint64_t& hash, const uint64_t value) { hash = Mix(hash ^ value); }
void Stir(uint64_t& hash, const float value) { Stir(hash, uint64_t{std::bit_cast<uint32_t>(value)}); }

DrawBounds BoundsOf(const glm::vec4 sphere) { return {.center = glm::vec3(sphere), .radius = sphere.w}; }

} // namespace

size_t DrawTracker::KeyHash::operator()(const Key& key) const {
	return static_cast<size_t>(
		Mix(key.entity ^ (uint64_t{key.part} << 40U) ^ (static_cast<uint64_t>(key.shape) << 60U))
	);
}

const DrawChanges& DrawTracker::Diff(const RenderFrame& frame, const MovesVertices& moves_vertices) {
	changes_.everything = pass_ == 0;
	changes_.added.clear();
	changes_.moved.clear();
	changes_.removed.clear();
	std::swap(changes_.removed, repeated_);
	++pass_;
	StampAssets(frame);
	materials_.clear();
	nextOrder_.clear();

	const size_t tracked = index_.size();
	size_t found = 0;
	size_t next = 0;
	flecs::entity_t mesh = 0; // the last draw's: a table's draws share one
	uint64_t mesh_stamp = 0;
	for (uint32_t i = 0; i < frame.draws.size(); ++i) {
		const DrawItem& item = frame.draws[i];
		if (!CastsShadow(frame, item)) continue;
		if (item.mesh != mesh) {
			mesh = item.mesh;
			mesh_stamp = StampOf(mesh);
		}
		const CastMaterial material = CastMaterialOf(frame, item, moves_vertices);
		const Key key{.entity = item.entity, .part = item.part, .shape = item.shape};
		const State state{
			.transform = item.transform,
			.shape_size = item.shape_size,
			.bounds = glm::vec4(item.bounds.center, item.bounds.radius),
			.mesh = item.mesh,
			.mesh_stamp = mesh_stamp,
			.pose = item.extra < frame.skins.size() ? uint64_t{frame.skins[item.extra].pose_version} + 1 : 0,
			.material = material.key,
			.flags = item.flags,
		};
		Slot* slot = Find(key, next);
		if (slot == nullptr) {
			changes_.added.push_back(i);
			Add(key, state);
			continue;
		}
		if (slot->seen == pass_) {
			changes_.added.push_back(i);
			repeated_.push_back({.entity = item.entity, .part = item.part, .old_bounds = item.bounds});
			continue;
		}
		++found;
		slot->seen = pass_;
		slot->position = static_cast<uint32_t>(nextOrder_.size());
		nextOrder_.push_back(static_cast<uint32_t>(slot - slots_.data()));
		if (material.moves_vertices || slot->state != state) {
			changes_.moved.push_back({.draw = i, .old_bounds = BoundsOf(slot->state.bounds)});
			slot->state = state;
		}
	}
	if (found < tracked) {
		for (const uint32_t at : order_) {
			const Slot& slot = slots_[at];
			if (slot.seen == pass_) continue;
			changes_.removed.push_back(
				{.entity = slot.key.entity, .part = slot.key.part, .old_bounds = BoundsOf(slot.state.bounds)}
			);
			index_.erase(slot.key);
			free_.push_back(at);
		}
	}
	std::swap(order_, nextOrder_);
	return changes_;
}

void DrawTracker::InvalidateAll() {
	slots_.clear();
	free_.clear();
	index_.clear();
	order_.clear();
	repeated_.clear();
	pass_ = 0;
}

DrawTracker::Slot* DrawTracker::Find(const Key& key, size_t& next) {
	// Extraction keeps its order, so a draw mostly follows the one it followed last Frame, whatever came before them.
	if (next < order_.size() && slots_[order_[next]].key == key) return &slots_[order_[next++]];
	const auto it = index_.find(key);
	if (it == index_.end()) return nullptr;
	Slot& slot = slots_[it->second];
	if (slot.seen != pass_) next = size_t{slot.position} + 1;
	return &slot;
}

void DrawTracker::Add(const Key& key, const State& state) {
	const Slot slot{
		.key = key,
		.state = state,
		.seen = pass_,
		.position = static_cast<uint32_t>(nextOrder_.size()),
	};
	auto at = static_cast<uint32_t>(slots_.size());
	if (free_.empty()) {
		slots_.push_back(slot);
	}
	else {
		at = free_.back();
		free_.pop_back();
		slots_[at] = slot;
	}
	index_.emplace(key, at);
	nextOrder_.push_back(at);
}

void DrawTracker::StampAssets(const RenderFrame& frame) {
	stamps_.clear();
	for (const FrameAsset& asset : frame.assets) {
		if (asset.kind != assets::AssetType::Texture && asset.kind != assets::AssetType::Mesh) continue;
		uint64_t stamp = Mix(asset.version);
		if (asset.kind == assets::AssetType::Texture && asset.data != nullptr) {
			// These change without a new version.
			const auto& image = *static_cast<const assets::ImageData*>(asset.data);
			Stir(stamp, static_cast<uint64_t>(image.width));
			Stir(stamp, static_cast<uint64_t>(image.height));
			Stir(stamp, uint64_t{image.rgba.size()});
			Stir(stamp, static_cast<uint64_t>(image.sampler.filter));
			Stir(stamp, static_cast<uint64_t>(image.sampler.wrap));
		}
		stamps_.emplace(asset.id, stamp);
	}
}

uint64_t DrawTracker::StampOf(const flecs::entity_t asset) const {
	const auto stamp = stamps_.find(asset);
	return stamp != stamps_.end() ? stamp->second : 0;
}

DrawTracker::CastMaterial
DrawTracker::CastMaterialOf(const RenderFrame& frame, const DrawItem& item, const MovesVertices& moves_vertices) {
	if (item.material >= frame.materials.size()) return {.key = ~uint64_t{0}}; // not drawn
	const RenderMaterial& own = frame.materials[item.material];
	const RenderMaterial* part =
		item.part_material < frame.materials.size() ? &frame.materials[item.part_material] : nullptr;
	// Nearly every material: it casts the whole shape, both faces or one.
	const auto plain = [](const RenderMaterial& m) { return m.surface_shader == 0 && m.fields.alpha_cutoff <= 0.0F; };
	if (plain(own) && (part == nullptr || plain(*part))) {
		return {.key = own.fields.double_sided || (part != nullptr && part->fields.double_sided) ? 1U : 0U};
	}
	const auto [it, added] = materials_.try_emplace((uint64_t{item.material} << 32U) | item.part_material);
	if (!added) return it->second;

	const RenderMaterial material = DrawnMaterial(frame, item);
	const assets::Material& fields = material.fields;
	uint64_t key = Mix(material.surface_shader);
	const auto add = [&](const auto... values) { (Stir(key, values), ...); };
	const auto add_texture = [&](const flecs::entity_t texture) { add(uint64_t{texture}, StampOf(texture)); };
	add(uint64_t{fields.double_sided}, fields.alpha_cutoff);
	if (fields.alpha_cutoff > 0.0F) {
		add_texture(material.albedo); // all the standard shader cuts out by
		if (material.surface_shader != 0) {
			add(uint64_t{std::bit_cast<uint32_t>(fields.color)}, uint64_t{std::bit_cast<uint32_t>(fields.emissive)});
			add(fields.metallic, fields.roughness, fields.emissive_strength);
			add(fields.normal_scale, fields.occlusion_strength);
			add(uint64_t{fields.unlit}, uint64_t{material.own_flags});
			for (const flecs::entity_t map : {material.normal_map, material.orm_map, material.emissive_map}) {
				add_texture(map);
			}
			for (const flecs::entity_t texture : material.textures) {
				add_texture(texture);
			}
			for (const glm::vec4& param :
				 std::span(frame.surface_params).subspan(material.first_param, material.param_count)) {
				add(param.x, param.y, param.z, param.w);
			}
		}
	}
	it->second = {
		.key = key,
		.moves_vertices = material.surface_shader != 0 && moves_vertices(material.surface_shader),
	};
	return it->second;
}

} // namespace engine::render
