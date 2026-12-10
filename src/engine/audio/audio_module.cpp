#include "audio_module.hpp"

#include <string>

#include <nlohmann/json.hpp>

#include "audio_backend.hpp"
#include "audio_components.hpp"
#include "audio_play.hpp"
#include "engine/assets/assets.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/level/level.hpp"
#include "engine/scripting/scripting.hpp"

namespace engine::audio {

AudioModule::AudioModule(const flecs::world& world) {
	// No backend set before import: the null adapter, until RunApp sets the build's.
	if (!ecs::HasSingleton<AudioBackendSingleton>(world)) {
		SetBackend(world, nullptr);
	}

	// === Reflection
	assets::RegisterAssetRole<UseSound>(world);
	assets::RegisterAssetRole<UseMusic>(world);
	world.component<SoundHandle>().member<int>("handle");
	world.component<MusicHandle>().member<int>("handle");
	world.component<SoundEffect>().member<bool>("playing").member<float>("min_gap").member<float>("pitch_spread");
	world.component<AudioPlayState>();
	world.set<AudioPlayState>({});
	world.component<Music>().member<bool>("loop").member<float>("volume").member<bool>("playing");
	world.component<AudioMix>().member<float>("music_gain").member<float>("effects_gain");
	world.set<AudioMix>({});

	// === Scripting ===
	scripting::RegisterComponentForScripts(world, world.component<SoundEffect>());
	scripting::RegisterComponentForScripts(world, world.component<Music>());
	scripting::RegisterComponentMethodForScripts<&SoundEffect::Fire>(world, "Fire");
	scripting::RegisterAssetRoleForScripts<UseSound>(
		world,
		"Sound",
		[](const flecs::entity e, const std::string& path) {
			assets::Use<UseSound>(e, assets::LoadSound(e.world(), path));
		}
	);
	scripting::RegisterAssetRoleForScripts<UseMusic>(
		world,
		"Music",
		[](const flecs::entity e, const std::string& path) {
			assets::Use<UseMusic>(e, assets::LoadMusic(e.world(), path));
		}
	);

	// === Level loader ===
	level::RegisterComponentLoader(world, "sound_effect", [](const flecs::entity e, const nlohmann::json& j) {
		e.set<SoundEffect>({
			.min_gap = j.value("min_gap", 0.0F),
			.pitch_spread = j.value("pitch_spread", 0.0F),
		});
		const std::string path = assets::ResolveAsset(e.world(), j.value("path", std::string{}));
		assets::Use<UseSound>(e, assets::LoadSound(e.world(), path));
		if (const std::string name = j.value("name", std::string{e.name().c_str()}); !name.empty()) {
			e.world().get_mut<AudioPlayState>().named_sounds[name] = e.id();
		}
	});
	level::RegisterComponentLoader(world, "music", [](const flecs::entity e, const nlohmann::json& j) {
		e.set<Music>({
			.loop = j.value("loop", false),
			.volume = j.value("volume", 1.0F),
		});
		const std::string path = assets::ResolveAsset(e.world(), j.value("path", std::string{}));
		assets::Use<UseMusic>(e, assets::LoadMusic(e.world(), path));
	});

	// === Handle observers ===
	// A sound or track is loaded when a pair first names it, so its first play doesn't wait on the file.
	world.observer("LoadUsedSound")
		.with<UseSound>(flecs::Wildcard)
		.self()
		.event(flecs::OnAdd)
		.each([](const flecs::entity user) { (void) SoundHandleOf(user); });
	world.observer("LoadUsedMusic")
		.with<UseMusic>(flecs::Wildcard)
		.self()
		.event(flecs::OnAdd)
		.each([](const flecs::entity user) {
			(void) MusicHandleOf(user);
			if (auto* music = user.try_get_mut<Music>()) {
				music->playing = false; // a new track starts from the top
			}
		});
	// The Asset's file goes with the Asset. World teardown skips it: the backend frees every sound when it goes.
	world.observer<const SoundHandle>("UnloadSound")
		.event(flecs::OnRemove)
		.each([](const flecs::entity asset, const SoundHandle& sound) {
			if (sound.handle >= 0 && !ecs_is_fini(ecs_get_world(asset.world().c_ptr()))) {
				asset.world().get<AudioBackendSingleton>().backend->UnloadSound(sound.handle);
			}
		});
	world.observer<const MusicHandle>("UnloadMusic")
		.event(flecs::OnRemove)
		.each([](const flecs::entity asset, const MusicHandle& music) {
			if (music.handle >= 0 && !ecs_is_fini(ecs_get_world(asset.world().c_ptr()))) {
				asset.world().get<AudioBackendSingleton>().backend->UnloadMusic(music.handle);
			}
		});
	// A Music component taken away stops its track, so no track plays on with nothing to stop it. The track itself goes with
	// the last (UseMusic, track) pair.
	world.observer<const Music>("StopRemovedMusic")
		.event(flecs::OnRemove)
		.each([](const flecs::entity e, const Music&) {
			const flecs::entity track = e.target<UseMusic>();
			const auto* loaded = track.is_valid() ? track.try_get<MusicHandle>() : nullptr;
			if (loaded != nullptr && loaded->handle >= 0 && !ecs_is_fini(ecs_get_world(e.world().c_ptr()))) {
				e.world().get<AudioBackendSingleton>().backend->StopMusic(loaded->handle);
			}
		});

	// === SYSTEM: SoundEffectPlayback ===
	world.system<SoundEffect>("SoundEffectPlayback")
		.kind(flecs::OnUpdate)
		.each([](const flecs::iter& it, const size_t i, SoundEffect& sfx) {
			if (!sfx.playing) return;
			sfx.playing = false;
			PlaySound(
				it.world(),
				SoundHandleOf(it.entity(i)),
				{.min_gap = sfx.min_gap, .pitch_spread = sfx.pitch_spread}
			);
		});

	// === SYSTEM: MusicPlayback ===
	// Not Pausable: music keeps playing, and follows AudioMix::music_gain, while a scene is paused.
	world.system<Music>("MusicPlayback")
		.kind(flecs::OnUpdate)
		.each([](const flecs::iter& it, const size_t i, Music& music) {
			const int handle = MusicHandleOf(it.entity(i));
			if (handle < 0) return;
			auto& backend = *it.world().get<AudioBackendSingleton>().backend;
			// First, so a track never starts at the level it last had.
			backend.SetMusicVolume(handle, music.volume * it.world().get<AudioMix>().music_gain);
			if (!music.playing) {
				music.playing = true;
				backend.PlayMusic(handle, music.loop);
			}
		});

	// === Script global: PlaySoundHandle(int handle) ===
	scripting::RegisterGlobalFunctionForScripts(
		world,
		scripting::ScriptMethodSignature{
			.name = "PlaySoundHandle",
			.return_type = scripting::ScriptValueType::MakeVoid(),
			.params = {{.type = scripting::ScriptValueType::MakeInt(), .by_reference = false, .name = "handle"}},
		},
		[](const scripting::ScriptCallContext& ctx, const flecs::world& w) { PlaySound(w, ctx.GetArgInt(0)); }
	);

	// === Script global: PlaySound(handle, pitch, volume) ===
	scripting::RegisterGlobalFunctionForScripts(
		world,
		scripting::ScriptMethodSignature{
			.name = "PlaySound",
			.return_type = scripting::ScriptValueType::MakeVoid(),
			.params =
				{{.type = scripting::ScriptValueType::MakeInt(), .by_reference = false, .name = "handle"},
				 {.type = scripting::ScriptValueType::MakeFloat(), .by_reference = false, .name = "pitch"},
				 {.type = scripting::ScriptValueType::MakeFloat(), .by_reference = false, .name = "volume"}},
		},
		[](const scripting::ScriptCallContext& ctx, const flecs::world& w) {
			PlaySound(w, ctx.GetArgInt(0), {.pitch = ctx.GetArgFloat(1), .volume = ctx.GetArgFloat(2)});
		}
	);

	// === Script globals: PlaySoundOptions(handle, min_gap, pitch_spread), FindSound(name) ===
	scripting::RegisterGlobalFunctionForScripts(
		world,
		scripting::ScriptMethodSignature{
			.name = "PlaySoundOptions",
			.return_type = scripting::ScriptValueType::MakeVoid(),
			.params =
				{{.type = scripting::ScriptValueType::MakeInt(), .by_reference = false, .name = "handle"},
				 {.type = scripting::ScriptValueType::MakeFloat(), .by_reference = false, .name = "min_gap"},
				 {.type = scripting::ScriptValueType::MakeFloat(), .by_reference = false, .name = "pitch_spread"}},
		},
		[](const scripting::ScriptCallContext& ctx, const flecs::world& w) {
			PlaySound(w, ctx.GetArgInt(0), {.min_gap = ctx.GetArgFloat(1), .pitch_spread = ctx.GetArgFloat(2)});
		}
	);
	scripting::RegisterGlobalFunctionForScripts(
		world,
		scripting::ScriptMethodSignature{
			.name = "FindSound",
			.return_type = scripting::ScriptValueType::MakeInt(),
			.params = {{.type = scripting::ScriptValueType::MakeString(), .by_reference = false, .name = "name"}},
		},
		[](scripting::ScriptCallContext& ctx, const flecs::world& w) {
			ctx.SetReturnInt(FindSound(w, ctx.GetArgString(0)));
		}
	);

	ecs::Log(world).info(
		"[AudioModule] Registered audio components, Asset Roles, handle observers, and script globals"
	);
}

} // namespace engine::audio
