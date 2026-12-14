#include "timer_module.hpp"

#include <algorithm>
#include <cmath>
#include <spdlog/spdlog.h>
#include <string>

#include <flecs.h>
#include <nlohmann/json.hpp>

#include "engine/ecs/ecs.hpp"
#include "engine/level/level.hpp"
#include "engine/scripting/scripting.hpp"
#include "timer_components.hpp"

namespace engine::timer {

float Ease(const EasingType type, float t) {
	t = std::clamp(t, 0.0F, 1.0F);
	switch (type) {
	case EasingType::EaseInQuad: return t * t;
	case EasingType::EaseOutQuad: return t * (2.0F - t);
	case EasingType::EaseInOutQuad: return t < 0.5F ? 2.0F * t * t : -1.0F + (4.0F - 2.0F * t) * t;
	case EasingType::SmoothStep: return t * t * (3.0F - 2.0F * t);
	case EasingType::EaseInCubic: return t * t * t;
	case EasingType::EaseOutCubic:
	{
		const float u = 1.0F - t;
		return 1.0F - u * u * u;
	}
	case EasingType::EaseInOutCubic:
	{
		if (t < 0.5F) return 4.0F * t * t * t;
		const float u = -2.0F * t + 2.0F;
		return 1.0F - u * u * u / 2.0F;
	}
	case EasingType::EaseOutBack:
	{
		constexpr float c1 = 1.70158F;
		constexpr float c3 = c1 + 1.0F;
		const float u = t - 1.0F;
		return 1.0F + c3 * u * u * u + c1 * u * u;
	}
	case EasingType::EaseOutElastic:
	{
		if (t <= 0.0F || t >= 1.0F) return t; // exact endpoints
		constexpr float c4 = 2.0F * 3.14159265358979F / 3.0F;
		return std::pow(2.0F, -10.0F * t) * std::sin((t * 10.0F - 0.75F) * c4) + 1.0F;
	}
	default: return t; // Linear
	}
}

TimerModule::TimerModule(const flecs::world& world) {
	ecs::RegisterPipelineTags(world); // a bare world has no Pausable
	// === Reflection ===
	world.component<Timer>()
		.member<float>("remaining")
		.member<float>("duration")
		.member<bool>("repeat")
		.member<bool>("expired");
	world.component<Cooldown>().member<float>("remaining").member<float>("duration").member<float>("progress");
	world.component<EasingType>()
		.constant("Linear", EasingType::Linear)
		.constant("EaseInQuad", EasingType::EaseInQuad)
		.constant("EaseOutQuad", EasingType::EaseOutQuad)
		.constant("EaseInOutQuad", EasingType::EaseInOutQuad)
		.constant("SmoothStep", EasingType::SmoothStep)
		.constant("EaseInCubic", EasingType::EaseInCubic)
		.constant("EaseOutCubic", EasingType::EaseOutCubic)
		.constant("EaseInOutCubic", EasingType::EaseInOutCubic)
		.constant("EaseOutBack", EasingType::EaseOutBack)
		.constant("EaseOutElastic", EasingType::EaseOutElastic);
	world.component<Tween>()
		.member<float>("elapsed")
		.member<float>("duration")
		.member<float>("from")
		.member<float>("to")
		.member<int>("easing") // EasingType backed by int; exposed as int to scripts
		.member<float>("value")
		.member<bool>("done");

	// === Scripting ===
	scripting::RegisterComponentForScripts(world, world.component<Timer>());
	scripting::RegisterComponentForScripts(world, world.component<Cooldown>());
	scripting::RegisterComponentMethodForScripts<&Cooldown::Ready>(world, "Ready");
	scripting::RegisterComponentForScripts(world, world.component<Tween>());

	// Expose EasingType enum values as integer constants so scripts can use readable names.
	scripting::RegisterEnumConstantsForScripts<EasingType>(
		world,
		"Easing",
		{{"Linear", EasingType::Linear},
		 {"EaseInQuad", EasingType::EaseInQuad},
		 {"EaseOutQuad", EasingType::EaseOutQuad},
		 {"EaseInOutQuad", EasingType::EaseInOutQuad},
		 {"SmoothStep", EasingType::SmoothStep},
		 {"EaseInCubic", EasingType::EaseInCubic},
		 {"EaseOutCubic", EasingType::EaseOutCubic},
		 {"EaseInOutCubic", EasingType::EaseInOutCubic},
		 {"EaseOutBack", EasingType::EaseOutBack},
		 {"EaseOutElastic", EasingType::EaseOutElastic}}
	);

	// === Level loader ===
	level::RegisterComponentLoader(world, "timer", [](const flecs::entity e, const nlohmann::json& j) {
		Timer timer{};
		timer.remaining = j.value("remaining", timer.remaining);
		timer.duration = j.value("duration", timer.duration);
		timer.repeat = j.value("repeat", timer.repeat);
		timer.expired = j.value("expired", timer.expired);
		e.set<Timer>(timer);
	});
	level::RegisterComponentLoader(world, "cooldown", [](const flecs::entity e, const nlohmann::json& j) {
		Cooldown cooldown{};
		cooldown.remaining = j.value("remaining", cooldown.remaining);
		cooldown.duration = j.value("duration", cooldown.duration);
		e.set<Cooldown>(cooldown);
	});
	level::RegisterComponentLoader(world, "tween", [](const flecs::entity e, const nlohmann::json& j) {
		Tween tween{};
		tween.elapsed = j.value("elapsed", tween.elapsed);
		tween.duration = j.value("duration", tween.duration);
		tween.from = j.value("from", tween.from);
		tween.to = j.value("to", tween.to);
		tween.easing = j.value("easing", tween.easing);
		tween.value = j.value("value", tween.value);
		tween.done = j.value("done", tween.done);
		e.set<Tween>(tween);
	});

	// === SYSTEM: TimerAdvance ===
	std::ignore = world.system<Timer>("TimerAdvance")
					  .kind(flecs::OnUpdate)
					  .each([](const flecs::iter& it, size_t, Timer& t) {
						  if (t.remaining > 0.0F) {
							  t.remaining -= it.delta_time();
							  if (t.remaining <= 0.0F) {
								  t.expired = true;
								  if (t.repeat) {
									  t.remaining += t.duration;
								  }
							  }
						  }
					  })
					  .add<ecs::Pausable>();

	// === SYSTEM: CooldownAdvance ===
	std::ignore = world.system<Cooldown>("CooldownAdvance")
					  .kind(flecs::OnUpdate)
					  .each([](const flecs::iter& it, size_t, Cooldown& c) {
						  if (c.remaining > 0.0F) {
							  c.remaining = std::max(0.0F, c.remaining - it.delta_time());
						  }
						  c.progress = c.remaining > 0.0F && c.duration > 0.0F
										   ? std::clamp(1.0F - c.remaining / c.duration, 0.0F, 1.0F)
										   : 1.0F;
					  })
					  .add<ecs::Pausable>();

	// === SYSTEM: TweenAdvance ===
	std::ignore = world.system<Tween>("TweenAdvance")
					  .kind(flecs::OnUpdate)
					  .each([](const flecs::iter& it, size_t, Tween& tw) {
						  if (tw.done) return;
						  tw.elapsed += it.delta_time();
						  const float normalised =
							  tw.duration > 0.0F ? std::clamp(tw.elapsed / tw.duration, 0.0F, 1.0F) : 1.0F;
						  const float eased = Ease(tw.easing, normalised);
						  tw.value = tw.from + (tw.to - tw.from) * eased;
						  tw.done = tw.elapsed >= tw.duration;
					  })
					  .add<ecs::Pausable>();

	ecs::Log(world).info("[TimerModule] Registered timer, cooldown and tween systems with Flecs");
}

} // namespace engine::timer
