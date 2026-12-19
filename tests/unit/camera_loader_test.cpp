#include <memory>
#include <sstream>
#include <string>

#include <gtest/gtest.h>
#include <spdlog/pattern_formatter.h>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include "scoped_default_logger.hpp"
#include "engine/engine.hpp"

using test_support::ScopedDefaultLogger;

namespace {

using engine::render::Camera;
using engine::render::Projection;

struct CameraWorld {
	std::unique_ptr<engine::EngineContext> ctx = std::make_unique<engine::EngineContext>();

	// Loads one camera entity from a `camera` component body and returns its projection.
	Projection Load(const std::string& camera_json) const {
		flecs::world& world = *ctx->GetWorld();
		engine::level::LoadLevelFromSource(
			world,
			R"({"entities": [{"name": "Cam", "components": {"camera": )" + camera_json + "}}]}"
		);
		const flecs::entity cam = world.lookup("Cam");
		const Projection projection = cam.get<Camera>().projection;
		cam.destruct();
		return projection;
	}
};

TEST(CameraLoader, ProjectionLoadsPerspectiveOrthographicAndDefaultsWithoutWarning) {
	const CameraWorld w;
	const ScopedDefaultLogger log;
	EXPECT_EQ(w.Load(R"({"projection": "perspective"})"), Projection::Perspective);
	EXPECT_EQ(w.Load(R"({"projection": "orthographic"})"), Projection::Orthographic);
	EXPECT_EQ(w.Load(R"({})"), Projection::Perspective);
	EXPECT_EQ(log.Output().find("[warning]"), std::string::npos) << log.Output();
}

TEST(CameraLoader, AnUnknownProjectionWarnsOnceAndFallsBackToPerspective) {
	const CameraWorld w;
	const ScopedDefaultLogger log;
	EXPECT_EQ(w.Load(R"({"projection": "orthagraphic"})"), Projection::Perspective);

	const std::string out = log.Output();
	ASSERT_NE(out.find("orthagraphic"), std::string::npos) << out;
	EXPECT_EQ(out.find("[warning]", out.find("[warning]") + 1), std::string::npos) << out;
	EXPECT_NE(out.find("'Cam'"), std::string::npos) << out;
	EXPECT_NE(out.find("'orthographic'"), std::string::npos) << out;
}

} // namespace
