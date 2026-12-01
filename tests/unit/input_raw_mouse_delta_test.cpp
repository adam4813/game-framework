#include <memory>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

using engine::input::InputState;

namespace {

// A headless platform that reports one hand movement the way the Raylib backend does: the scaled delta follows the
// canvas scale, the raw delta is window pixels and does not.
class ScaledMousePlatform : public engine::platform::HeadlessPlatform {
public:
	glm::vec2 window_delta{};
	float canvas_per_window{1.0F};

	[[nodiscard]] glm::vec2 MouseDelta() const override { return window_delta * canvas_per_window; }
	[[nodiscard]] glm::vec2 MouseDeltaRaw() const override { return window_delta; }
};

struct Seen {
	engine::input::MouseCoord relative;
	engine::input::MouseCoord raw_relative;
};

Seen RunFrame(const float canvas_per_window) {
	auto ctx = std::make_unique<engine::EngineContext>(std::make_unique<ScaledMousePlatform>());
	auto* platform = static_cast<ScaledMousePlatform*>(ctx->GetPlatform());
	platform->window_delta = {10.0F, -4.0F};
	platform->canvas_per_window = canvas_per_window;

	auto& world = *ctx->GetWorld();
	Seen seen{};
	const auto probe = world.system("Probe").kind(flecs::OnUpdate).run([&](const flecs::iter& it) {
		const auto& input = it.world().get<InputState>();
		seen = {input.mouse.relative, input.mouse.raw_relative};
	});
	engine::fixed_step::RunFrame(world, 1.0F / 60.0F);
	probe.destruct();
	return seen;
}

TEST(InputRawMouseDelta, RawDeltaIgnoresCanvasScaleWhileScaledDeltaFollowsIt) {
	const Seen small = RunFrame(0.5F);
	const Seen large = RunFrame(2.0F);

	EXPECT_EQ(small.raw_relative.x, 10.0F);
	EXPECT_EQ(small.raw_relative.y, -4.0F);
	EXPECT_EQ(large.raw_relative.x, small.raw_relative.x);
	EXPECT_EQ(large.raw_relative.y, small.raw_relative.y);

	EXPECT_EQ(small.relative.x, 5.0F);
	EXPECT_EQ(large.relative.x, 20.0F);
}

TEST(InputRawMouseDelta, HeadlessPlatformReportsZero) {
	engine::platform::HeadlessPlatform platform;
	EXPECT_EQ(platform.MouseDeltaRaw(), glm::vec2{});
}

} // namespace
