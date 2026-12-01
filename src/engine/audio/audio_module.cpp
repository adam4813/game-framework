#include "audio_module.hpp"

#include <string>

#include <nlohmann/json.hpp>

#include "audio_components.hpp"
#include "audio_play.hpp"
#include "engine/assets/assets_module.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/level/level.hpp"
#include "engine/platform/platform.hpp"
#include "engine/scripting/scripting.hpp"

namespace engine::audio {

AudioModule::AudioModule(const flecs::world& world) {
	// === Reflection
	world.component<SoundEffect>()
		.member<std::string>("path")
		.member<int>("handle")
		.member<bool>("playing")
		.member<float>("min_gap")
		.member<float>("pitch_spread");
	world.component<AudioPlayState>();
	world.set<AudioPlayState>({});
	world.component<Music>().member<std::string>("path").member<int>("handle").member<bool>("loop").member<float>("volume").member<bool>("playing");
	world.component<AudioMix>().member<float>("music_gain").member<float>("effects_gain");
	world.set<AudioMix>({});

	// === Scripting ===
	scripting::RegisterComponentForScripts(world, world.component<SoundEffect>());
	scripting::RegisterComponentForScripts(world, world.component<Music>());
	scripting::RegisterComponentMethodForScripts<&SoundEffect::Fire>(world, "Fire");

	// === Level loader ===
	level::RegisterComponentLoader(world, "sound_effect", [](const flecs::entity e, const nlohmann::json& j) {
		e.set<SoundEffect>({
			.path = assets::ResolveAsset(e.world(), j.value("path", std::string{})),
			.min_gap = j.value("min_gap", 0.0F),
			.pitch_spread = j.value("pitch_spread", 0.0F),
		});
		if (const std::string name = j.value("name", std::string{e.name().c_str()}); !name.empty()) {
			e.world().get_mut<AudioPlayState>().named_sounds[name] = e.id();
		}
	});
	level::RegisterComponentLoader(world, "music", [](const flecs::entity e, const nlohmann::json& j) {
		e.set<Music>({
			.path = assets::ResolveAsset(e.world(), j.value("path", std::string{})),
			.loop = j.value("loop", false),
			.volume = j.value("volume", 1.0F),
		});
	});

	// === Path-asset resolvers ===
	assets::RegisterPathAsset<SoundEffect>(world, assets::AssetType::Sound);
	assets::RegisterPathAsset<Music>(world, assets::AssetType::Music);

	// === SYSTEM: SoundEffectPlayback ===
	world.system<SoundEffect>("SoundEffectPlayback")
		.kind(flecs::OnUpdate)
		.each([](const flecs::iter& it, size_t, SoundEffect& sfx) {
			if (!sfx.playing) return;
			sfx.playing = false;
			PlaySound(it.world(), sfx.handle, {.min_gap = sfx.min_gap, .pitch_spread = sfx.pitch_spread});
		});

	// === SYSTEM: MusicPlayback ===
	// Not Pausable: music keeps streaming, and follows AudioMix::music_gain, while a scene is paused.
	world.system<Music>("MusicPlayback")
		.kind(flecs::OnUpdate)
		.each([](const flecs::iter& it, size_t, Music& music) {
			if (music.handle < 0) return;
			auto* platform = it.world().get<platform::PlatformRef>().ptr;
			if (!music.playing) {
				music.playing = true;
				platform->PlayMusic(music.handle, music.loop);
			}
			platform->SetMusicVolume(music.handle, music.volume * it.world().get<AudioMix>().music_gain);
			platform->UpdateMusic(music.handle);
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

	ecs::Log(world).info("[AudioModule] Registered audio registry, components, resolve observers, and script globals");
}

} // namespace engine::audio
