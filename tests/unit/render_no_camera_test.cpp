#include <gtest/gtest.h>

#include <memory>
#include <sstream>
#include <string>
#include <string_view>

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include "engine/engine.hpp"

namespace {

// Captures spdlog's default logger into a string for one test, then restores it.
class CapturedLog {
public:
	CapturedLog() : previous_(spdlog::default_logger()) {
		spdlog::set_default_logger(
			std::make_shared<spdlog::logger>("default", std::make_shared<spdlog::sinks::ostream_sink_st>(out_))
		);
	}
	~CapturedLog() { spdlog::set_default_logger(previous_); }

	CapturedLog(const CapturedLog&) = delete;
	CapturedLog& operator=(const CapturedLog&) = delete;
	CapturedLog(CapturedLog&&) = delete;
	CapturedLog& operator=(CapturedLog&&) = delete;

	[[nodiscard]] int Count(const std::string_view text) const {
		const std::string all = out_.str();
		int n = 0;
		for (auto pos = all.find(text); pos != std::string::npos; pos = all.find(text, pos + text.size())) ++n;
		return n;
	}

private:
	std::shared_ptr<spdlog::logger> previous_;
	std::ostringstream out_;
};

// A world with no Camera but a drawn cube, run for many Frames. Destroying the context afterward is the leak check: in
// a Debug build Flecs asserts LEAK_DETECTED if any iterator wasn't finished.
TEST(RenderNoCamera, FramesWithoutACameraLeakNoIteratorAndLogTheMissingCameraOnce) {
	const CapturedLog log;
	{
		auto ctx = std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>());
		auto& world = *ctx->GetWorld();
		world.entity("Floor")
			.set<engine::spatial::Transform>({.position = {0, 0, 0}})
			.set<engine::render::CubePrimitive>({})
			.set<engine::render::Material>({});

		for (int frame = 0; frame < 30; ++frame) {
			engine::fixed_step::RunFrame(world, 1.0F / 60.0F);
		}
	}
	EXPECT_EQ(log.Count("No camera found"), 1);
}

// The warning is armed again once a Camera has been seen, so losing the camera a second time is logged again.
TEST(RenderNoCamera, LosingTheCameraAgainLogsAgain) {
	const CapturedLog log;
	auto ctx = std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>());
	auto& world = *ctx->GetWorld();
	engine::fixed_step::RunFrame(world, 1.0F / 60.0F);
	const auto camera = world.entity("Camera").set<engine::spatial::Transform>({}).set<engine::render::Camera>({});
	engine::fixed_step::RunFrame(world, 1.0F / 60.0F);
	camera.destruct();
	engine::fixed_step::RunFrame(world, 1.0F / 60.0F);
	engine::fixed_step::RunFrame(world, 1.0F / 60.0F);
	EXPECT_EQ(log.Count("No camera found"), 2);
}

// The same through whole Frames: extraction has no Camera gate, so the cube is still extracted every Frame, and the
// Frames log at most one line between them.
TEST(RenderNoCamera, WholeFramesWithoutACameraStillExtractTheDrawsAndLogAtMostOneLine) {
	auto ctx = std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>());
	auto& world = *ctx->GetWorld();
	const auto floor = world.entity("Floor")
						   .set<engine::spatial::Transform>({})
						   .set<engine::render::CubePrimitive>({})
						   .set<engine::render::Material>({});
	int lines = 0;
	{
		const CapturedLog log;
		for (int frame = 0; frame < 30; ++frame) {
			engine::fixed_step::RunFrame(world, 1.0F / 60.0F);
			const auto& frame_data = world.get<engine::render::RenderFrame>();
			ASSERT_EQ(frame_data.draws.size(), 1U) << "frame " << frame;
			EXPECT_EQ(frame_data.draws[0].entity, floor.id());
			EXPECT_TRUE(frame_data.views.empty());
		}
		lines = log.Count("\n");
	}
	EXPECT_LE(lines, 1);
	ctx.reset(); // a leaked iterator asserts LEAK_DETECTED here in a Debug build
}

} // namespace
