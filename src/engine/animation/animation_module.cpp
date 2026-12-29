#include "animation_module.hpp"

#include <algorithm>
#include <string>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "animation_components.hpp"
#include "animation_playback.hpp"
#include "engine/assets/assets.hpp"
#include "engine/core/core.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/level/level.hpp"
#include "engine/scene/scene.hpp"
#include "engine/scripting/scripting.hpp"

namespace engine::animation {

AnimationModule::AnimationModule(const flecs::world& world) {
	// === Reflection ===
	assets::RegisterAssetRole<UseAnimationSet>(world);
	world.component<AnimationPlayer>()
		.member<std::string>("clip")
		.member<int>("clip_index")
		.member<float>("clip_duration")
		.member<float>("time")
		.member<float>("speed")
		.member<bool>("loop")
		.member<bool>("playing");
	world.component<UnboundAnimationWarned>();
	// The pose is the render module's to write (PoseSkeletons); the Explorer shows its version and bounds.
	world.component<PoseBounds>().member<glm::vec3>("center").member<float>("radius");
	world.component<SkeletonPose>().member(&SkeletonPose::version, "version").member(&SkeletonPose::bounds, "bounds");

	// === Scripting ===
	scripting::RegisterComponentForScripts(world, world.component<AnimationPlayer>());
	assets::RegisterAssetRoleForScripts<UseAnimationSet>(world, "AnimationSet");

	// === Level loaders ===
	level::RegisterComponentLoader(world, "skeletal_animation_set", [](const flecs::entity e, const nlohmann::json& j) {
		assets::UsePath<UseAnimationSet>(e, core::ResolveAsset(e.world(), j.value("path", std::string{})));
	});
	level::RegisterComponentLoader(world, "animation", [](const flecs::entity e, const nlohmann::json& j) {
		AnimationPlayer p{};
		p.clip = j.value("clip", p.clip);
		p.speed = j.value("speed", p.speed);
		p.loop = j.value("loop", p.loop);
		p.playing = j.value("playing", p.playing);
		e.set<AnimationPlayer>(p);
	});

	// === SYSTEM: BindSkeletalClips ===
	// Resolves a player's clip name against its animation-set Asset's clips once, so it doesn't depend on the order
	// the pair and the player's OnSet arrive in. An empty name is the first clip; an unknown name warns once (the
	// player is bound right after) and falls back to the first clip.
	world.system<AnimationPlayer>("BindSkeletalClips")
		.with<UseAnimationSet>(flecs::Wildcard)
		.kind(flecs::OnUpdate)
		.each([](flecs::iter& it, size_t i, AnimationPlayer& player) {
			if (player.clip_index >= 0) return;
			const auto* set = it.stage().entity(it.pair(1).second()).try_get<assets::AnimationClips>();
			if (set == nullptr) return;
			const auto& clips = set->clips;
			const auto name = std::string{it.entity(i).name().c_str()};
			if (clips.empty()) {
				// Bind to an empty clip so the player stops looking unbound; nothing is drawn for it.
				ecs::Log(it.stage()).warn("[Animation] '{}' has an animation set with no clips", name);
				player.clip_index = 0;
				return;
			}
			const auto found = std::ranges::find(clips, player.clip, &assets::AnimationClip::name);
			if (!player.clip.empty() && found == clips.end()) {
				ecs::Log(it.stage())
					.warn("[Animation] '{}' has no clip '{}'; playing '{}'", name, player.clip, clips.front().name);
			}
			const auto index = player.clip.empty() || found == clips.end() ? 0 : found - clips.begin();
			player.clip_index = static_cast<int>(index);
			player.clip_duration = clips[static_cast<size_t>(index)].duration;
		})
		.add<scene::GameScene>();

	// === SYSTEM: AdvanceAnimation ===
	// Headless playback: knows nothing of meshes, so any Animation Kind's bound players advance here.
	world.system<AnimationPlayer>("AdvanceAnimation")
		.kind(flecs::OnUpdate)
		.each([](const flecs::iter& it, size_t i, AnimationPlayer& player) {
			if (AdvanceAnimation(player, it.delta_time())) return;
			const auto entity = it.entity(i);
			if (entity.has<UnboundAnimationWarned>()) return;
			ecs::Log(it.stage())
				.warn(
					"[Animation] '{}' has an AnimationPlayer no Animation Kind has bound; it will not play",
					std::string{entity.name().c_str()}
				);
			entity.add<UnboundAnimationWarned>();
		})
		.add<ecs::Pausable>()
		.add<scene::GameScene>();

	ecs::Log(world).info("[AnimationModule] Registered animation systems with Flecs");
}

} // namespace engine::animation
