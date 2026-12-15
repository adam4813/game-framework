#include "skeleton_posing.hpp"

#include <string>
#include <vector>

#include "engine/animation/animation.hpp"
#include "engine/assets/assets.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/profiling/profiling.hpp"
#include "engine/scene/scene.hpp"
#include "render_components.hpp"

namespace engine::render {

namespace {

// The skin of the mesh Asset `mesh`, or null for a mesh with none (or a model file that failed to load).
const assets::MeshSkin* SkinOf(const flecs::entity mesh) {
	const auto* asset = mesh.try_get<assets::MeshAsset>();
	return asset != nullptr && asset->skin.has_value() ? &*asset->skin : nullptr;
}

std::string Join(const std::vector<std::string>& names) {
	std::string joined;
	for (const std::string& name : names) {
		joined += (joined.empty() ? "'" : ", '") + name + "'";
	}
	return joined;
}

} // namespace

void RegisterSkeletonPosing(const flecs::world& world) {
	// === SYSTEM: AttachSkeletonPoses ===
	// One check per table (UseMesh is exclusive, so a table has one mesh); the add lands at the sync point Flecs puts
	// before PoseSkeletons, which reads SkeletonPose, so a new model is posed the Frame it appears. A system, not an
	// observer: the pair is often inherited through IsA, and an entity can gain a skinned mesh by a prefab's change or
	// a mesh swap as well as by its own add; the per-table check catches every way at the cost of one lookup a table.
	world.system("AttachSkeletonPoses")
		.with<UseMesh>(flecs::Wildcard) // field 0: self or inherited through IsA
		.without<animation::SkeletonPose>()
		.write<animation::SkeletonPose>()
		.kind(flecs::OnUpdate)
		.run([](flecs::iter& it) {
			while (it.next()) {
				if (SkinOf(it.pair(0).second()) == nullptr) continue;
				for (const auto i : it) {
					it.entity(i).add<animation::SkeletonPose>();
				}
			}
		})
		.add<scene::GameScene>();

	// === SYSTEM: PoseSkeletons ===
	world.system<animation::SkeletonPose>("PoseSkeletons")
		.term_at(0)
		.self()                         // per entity, read by row
		.with<UseMesh>(flecs::Wildcard) // field 1
		.with<const animation::AnimationPlayer>()
		.self()
		.optional() // field 2, read by row
		.with<animation::UseAnimationSet>(flecs::Wildcard)
		.optional() // field 3
		.kind(flecs::OnUpdate)
		.run([](flecs::iter& it) {
			profiling::Zone _zone{"Animation::PoseSkeletons"};
			std::vector<std::string> unmatched;
			while (it.next()) {
				const flecs::entity mesh = it.pair(1).second();
				const assets::MeshSkin* skin = SkinOf(mesh);
				if (skin == nullptr) {
					for (const auto i : it) {
						it.entity(i).remove<animation::SkeletonPose>();
					}
					continue;
				}
				const flecs::entity set = it.is_set(3) ? it.pair(3).second() : flecs::entity{};
				const auto* clips = set.is_valid() ? set.try_get<assets::AnimationClips>() : nullptr;
				const auto poses = it.field<animation::SkeletonPose>(0);
				const animation::AnimationPlayer* players =
					it.is_set(2) ? &it.field<const animation::AnimationPlayer>(2)[0] : nullptr;
				for (const auto i : it) {
					animation::PoseKey key{.mesh = mesh.id()};
					const assets::AnimationClip* clip = nullptr;
					if (players != nullptr
						&& clips != nullptr
						&& players[i].clip_index >= 0
						&& static_cast<size_t>(players[i].clip_index) < clips->clips.size()) {
						key = {
							.mesh = mesh.id(),
							.set = set.id(),
							.clip = players[i].clip_index,
							.time = players[i].time
						};
						clip = &clips->clips[static_cast<size_t>(players[i].clip_index)];
					}
					unmatched.clear();
					animation::UpdateSkeletonPose(poses[i], key, *skin, clip, unmatched);
					if (unmatched.empty()) continue;
					ecs::Log(it.stage())
						.warn(
							"[Animation] '{}': clip '{}' drives {}, which its skeleton lacks; those joints are ignored",
							std::string{it.entity(i).name().c_str()},
							clip != nullptr ? clip->name : std::string{},
							Join(unmatched)
						);
				}
			}
		})
		.add<scene::GameScene>();
}

} // namespace engine::render
