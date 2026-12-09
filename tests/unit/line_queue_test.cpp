#include <memory>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

using engine::core::Rgba;
using engine::render::Line3D;
using engine::render::LineQueue;

namespace {

constexpr Rgba kLinkColor{.r = 40, .g = 220, .b = 255, .a = 255};

// An engine world; the lines a Frame hands the Renderer are RenderFrame::lines.
struct LineWorld {
	std::unique_ptr<engine::EngineContext> ctx = std::make_unique<engine::EngineContext>();

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }

	// A camera at (0, 5, 5) looking down the -Z axis, so the Frame has a view.
	void AddCamera() const {
		World()
			.entity("Camera")
			.set<engine::spatial::Transform>({.position = {0.0F, 5.0F, 5.0F}})
			.set<engine::render::Camera>({});
	}

	void Push(const Line3D& line) const { World().get_mut<LineQueue>().lines.push_back(line); }

	void RunFrame() const { engine::fixed_step::RunFrame(World(), 1.0F / 60.0F); }

	[[nodiscard]] const std::vector<Line3D>& Drawn() const { return World().get<engine::render::RenderFrame>().lines; }
};

bool SameLine(const Line3D& a, const Line3D& b) {
	return a.from == b.from
		   && a.to == b.to
		   && a.color.r == b.color.r
		   && a.color.g == b.color.g
		   && a.color.b == b.color.b
		   && a.color.a == b.color.a;
}

TEST(LineQueue, AQueuedLineIsInTheFrameItWasPushed) {
	const LineWorld w;
	w.AddCamera();
	const Line3D link{.from = {-2.0F, 1.0F, 0.0F}, .to = {2.0F, 1.0F, 0.0F}, .color = kLinkColor};

	w.Push(link);
	w.RunFrame();

	ASSERT_EQ(w.Drawn().size(), 1U);
	EXPECT_TRUE(SameLine(w.Drawn().front(), link));
	EXPECT_TRUE(w.World().get<LineQueue>().lines.empty());
}

TEST(LineQueue, ALineIsInOnlyTheFrameItWasPushed) {
	const LineWorld w;
	w.AddCamera();
	w.Push({.from = {0.0F, 0.0F, 0.0F}, .to = {1.0F, 0.0F, 0.0F}, .color = kLinkColor});

	w.RunFrame();
	w.RunFrame();

	EXPECT_TRUE(w.Drawn().empty());
	EXPECT_TRUE(w.World().get<LineQueue>().lines.empty());
}

TEST(LineQueue, WithNoCameraTheQueueStillEmpties) {
	// A menu pushes lines no view draws; with no Renderer at all, they must not pile up either.
	const LineWorld w;
	for (int frame = 0; frame < 3; ++frame) {
		w.Push({.from = {0.0F, 0.0F, 0.0F}, .to = {1.0F, 0.0F, 0.0F}, .color = kLinkColor});
		w.RunFrame();
		EXPECT_TRUE(w.World().get<LineQueue>().lines.empty());
		EXPECT_LE(w.Drawn().size(), 1U);
	}
}

TEST(LineQueue, AScriptsDrawLine3DIsInThatFrame) {
	const LineWorld w;
	w.AddCamera();
	// A script runs on a child of its host entity.
	const auto linker = w.World().entity("Linker");
	w.World().entity().child_of(linker).set<engine::scripting::ScriptComponent>({.inline_source = R"(
		void Tick(Entity self, float dt) {
			Rgba cyan;
			cyan.r = 40;
			cyan.g = 220;
			cyan.b = 255;
			cyan.a = 255;
			DrawLine3D(vec3(-2, 1, 0), vec3(2, 1, 0), cyan);
		}
	)"});

	w.RunFrame();

	ASSERT_EQ(w.Drawn().size(), 1U);
	EXPECT_TRUE(
		SameLine(w.Drawn().front(), {.from = {-2.0F, 1.0F, 0.0F}, .to = {2.0F, 1.0F, 0.0F}, .color = kLinkColor})
	);
}

} // namespace
