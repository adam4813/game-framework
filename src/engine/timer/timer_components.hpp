#pragma once

namespace engine::timer {

// Easing curves. Every curve maps 0 to 0 and 1 to 1. Values are appended only: scripts and saved data hold the ints.
// EaseOutBack and EaseOutElastic overshoot 1 before settling, so their output leaves [0, 1]; all others stay inside it.
enum class EasingType : int {
	Linear,
	EaseInQuad,
	EaseOutQuad,
	EaseInOutQuad,
	SmoothStep,
	EaseInCubic,
	EaseOutCubic,
	EaseInOutCubic,
	EaseOutBack,
	EaseOutElastic
};

// Evaluates an easing curve at `t`. Pure and world-free: usable from UI animation, scripts and tests. `t` is clamped
// to [0, 1].
[[nodiscard]] float Ease(EasingType type, float t);

struct Timer {
	float remaining{0.0F};
	float duration{0.0F};
	bool repeat{false};
	bool expired{false};
};

struct Cooldown {
	float remaining{0.0F};
	float duration{0.0F};
	// Elapsed fraction 0..1 (1 when ready), written by CooldownAdvance. A reflected field, so a UI element binds to it
	// (ui::BindToEntityField(image, e, cooldown, "progress")) to drive an Image fill with no game system.
	float progress{1.0F};
	[[nodiscard]] bool Ready() const { return remaining <= 0.0F; }
};

struct Tween {
	float elapsed{0.0F};
	float duration{1.0F};
	float from{0.0F};
	float to{1.0F};
	EasingType easing{EasingType::Linear};
	float value{0.0F};
	bool done{false};
};

// Optional marker tag added to an entity when its Timer expires.
struct TimerExpired {};

} // namespace engine::timer
