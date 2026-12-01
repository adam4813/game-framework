#include <algorithm>
#include <array>
#include <memory>
#include <string_view>

#include <gtest/gtest.h>

#include "engine/ecs/pausable.hpp"
#include "engine/engine.hpp"
#include "engine/timer/timer.hpp"

using engine::timer::Ease;
using engine::timer::EasingType;

namespace {

constexpr std::array kAll{
	EasingType::Linear,
	EasingType::EaseInQuad,
	EasingType::EaseOutQuad,
	EasingType::EaseInOutQuad,
	EasingType::SmoothStep,
	EasingType::EaseInCubic,
	EasingType::EaseOutCubic,
	EasingType::EaseInOutCubic,
	EasingType::EaseOutBack,
	EasingType::EaseOutElastic,
};

bool Overshoots(const EasingType type) { return type == EasingType::EaseOutBack || type == EasingType::EaseOutElastic; }

} // namespace

// Ease is pure: no world exists in these tests.
TEST(TimerEasing, EveryCurveMapsZeroToZeroAndOneToOne) {
	for (const auto type : kAll) {
		EXPECT_FLOAT_EQ(Ease(type, 0.0F), 0.0F) << static_cast<int>(type);
		EXPECT_FLOAT_EQ(Ease(type, 1.0F), 1.0F) << static_cast<int>(type);
	}
}

TEST(TimerEasing, InputIsClamped) {
	for (const auto type : kAll) {
		EXPECT_FLOAT_EQ(Ease(type, -3.0F), 0.0F);
		EXPECT_FLOAT_EQ(Ease(type, 4.0F), 1.0F);
	}
}

TEST(TimerEasing, NonOvershootingCurvesAreMonotonicAndStayInRange) {
	for (const auto type : kAll) {
		if (Overshoots(type)) continue;
		float prev = 0.0F;
		for (int i = 1; i <= 100; ++i) {
			const float v = Ease(type, static_cast<float>(i) / 100.0F);
			EXPECT_GE(v, prev - 1e-6F) << static_cast<int>(type) << " at " << i;
			EXPECT_LE(v, 1.0F + 1e-6F);
			prev = v;
		}
	}
}

TEST(TimerEasing, OvershootingCurvesExceedOne) {
	for (const auto type : {EasingType::EaseOutBack, EasingType::EaseOutElastic}) {
		float peak = 0.0F;
		for (int i = 0; i <= 100; ++i) peak = std::max(peak, Ease(type, static_cast<float>(i) / 100.0F));
		EXPECT_GT(peak, 1.0F) << static_cast<int>(type);
	}
}

TEST(TimerEasing, KnownMidpoints) {
	EXPECT_FLOAT_EQ(Ease(EasingType::SmoothStep, 0.5F), 0.5F);
	EXPECT_FLOAT_EQ(Ease(EasingType::EaseInCubic, 0.5F), 0.125F);
	EXPECT_FLOAT_EQ(Ease(EasingType::EaseOutCubic, 0.5F), 0.875F);
	EXPECT_FLOAT_EQ(Ease(EasingType::EaseInOutCubic, 0.5F), 0.5F);
	EXPECT_FLOAT_EQ(Ease(EasingType::EaseInQuad, 0.5F), 0.25F);
}

TEST(TimerEasing, TweenUsesNewEasingAndIsPausable) {
	engine::EngineContext ctx(std::make_unique<engine::platform::HeadlessPlatform>());
	flecs::world& world = *ctx.GetWorld();

	const auto e = world.entity().set<engine::timer::Tween>(
		{.duration = 1.0F, .from = 0.0F, .to = 10.0F, .easing = EasingType::EaseInCubic}
	);
	world.progress(0.5F);
	EXPECT_NEAR(e.get<engine::timer::Tween>().value, 10.0F * 0.125F, 1e-4F);
	world.progress(0.5F);
	EXPECT_FLOAT_EQ(e.get<engine::timer::Tween>().value, 10.0F);
	EXPECT_TRUE(e.get<engine::timer::Tween>().done);

	bool found = false;
	bool pausable = false;
	world.query_builder().with(flecs::System).build().each([&](const flecs::entity sys) {
		if (std::string_view{sys.name().c_str()} != "TweenAdvance") return;
		found = true;
		pausable = sys.has<engine::ecs::Pausable>();
	});
	EXPECT_TRUE(found);
	EXPECT_TRUE(pausable);
}

TEST(TimerEasing, EnumConstantsAreReflected) {
	engine::EngineContext ctx(std::make_unique<engine::platform::HeadlessPlatform>());
	flecs::world& world = *ctx.GetWorld();
	const auto type = world.component<EasingType>();
	EXPECT_TRUE(type.lookup("EaseOutElastic").is_valid());
	EXPECT_TRUE(type.lookup("SmoothStep").is_valid());
}
