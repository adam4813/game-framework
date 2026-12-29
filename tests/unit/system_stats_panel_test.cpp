// The System Stats panel's exposure controls: what they edit is in the Frame drawn next, for the current scene only.
#include <map>
#include <memory>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"

using engine::render::PostProcess;
using engine::render::RenderFrame;

namespace {

// A debug UI with every panel open, where a test moves sliders and ticks checkboxes by label, for one Frame.
class PokedDebugUi final : public engine::debug::IDebugUiBackend {
public:
	std::map<std::string, float, std::less<>> sliders;
	std::map<std::string, bool, std::less<>> checkboxes;

	bool BeginPanel(std::string_view) override { return true; }
	bool SliderFloat(const std::string_view label, float& value, float, float) override {
		return Poke(sliders, label, value);
	}
	bool Checkbox(const std::string_view label, bool& value) override { return Poke(checkboxes, label, value); }

private:
	template<typename T>
	static bool Poke(std::map<std::string, T, std::less<>>& pokes, const std::string_view label, T& value) {
		const auto poke = pokes.find(label);
		if (poke == pokes.end()) return false;
		value = poke->second;
		pokes.erase(poke);
		return true;
	}
};

struct EmptyScene final : engine::scene::SceneBase {
	void Load(flecs::world&) override {}
	void Unload(flecs::world&) override {}
};
struct FirstTag {};
struct SecondTag {};

struct PanelWorld : test_support::EngineWorld {
	PokedDebugUi* ui{nullptr};

	PanelWorld() {
		auto backend = std::make_unique<PokedDebugUi>();
		ui = backend.get();
		engine::debug::SetBackend(World(), std::move(backend));
	}
	const RenderFrame& Frame() { return World().get<RenderFrame>(); }
};

TEST(SystemStatsPanel, ExposureEditsReachTheNextFrameWhetherOrNotTheLevelSetAny) {
	PanelWorld w;
	w.Step();
	EXPECT_FALSE(w.World().has<PostProcess>()) << "showing the panel edits nothing";

	w.ui->sliders["Exposure (EV)"] = 2.0F;
	w.Step();
	EXPECT_FLOAT_EQ(w.Frame().post_process.exposure, 2.0F);

	w.ui->sliders["Tone desaturation"] = 0.15F;
	w.Step();
	EXPECT_FLOAT_EQ(w.Frame().post_process.exposure, 2.0F) << "the other field is kept";
	EXPECT_FLOAT_EQ(w.Frame().post_process.tone_desaturation, 0.15F);

	w.ui->sliders["Bloom"] = 0.0F;
	w.Step();
	EXPECT_EQ(w.Frame().post_process.bloom, 0.0F);
}

TEST(SystemStatsPanel, AnEditEndsWithItsScene) {
	PanelWorld w;
	engine::scene::RegisterScene<FirstTag>(w.World(), std::make_shared<EmptyScene>());
	engine::scene::RegisterScene<SecondTag>(w.World(), std::make_shared<EmptyScene>());
	engine::scene::ActivateScene<FirstTag>(w.World());
	w.ui->sliders["Exposure (EV)"] = 2.0F;
	w.Step();
	ASSERT_FLOAT_EQ(w.Frame().post_process.exposure, 2.0F);

	engine::scene::ActivateScene<SecondTag>(w.World());
	w.Step();
	EXPECT_EQ(w.Frame().post_process.exposure, 0.0F);
}

TEST(SystemStatsPanel, TheDepthPrepassSwitchesLive) {
	PanelWorld w;
	w.Step();
	const bool before = w.Frame().settings.depth_prepass;
	w.ui->checkboxes["Depth prepass"] = !before;
	w.Step();
	EXPECT_EQ(w.Frame().settings.depth_prepass, !before);
}

TEST(SystemStatsPanel, FalseColorSwitchesTheView) {
	PanelWorld w;
	w.Step();
	EXPECT_FALSE(w.Frame().settings.false_color) << "off by default";
	w.ui->checkboxes["False color"] = true;
	w.Step();
	EXPECT_TRUE(w.Frame().settings.false_color);
}

} // namespace
