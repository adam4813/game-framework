#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

namespace test_support {

// The Frame length Step() uses unless a test passes its own: 60 Frames a second.
inline constexpr float kFrameSeconds = 1.0F / 60.0F;

// Runs the system named `name` once, whatever its phase, scene tag or pipeline, so a test can drive one system of a
// world with no active scene. Systems a module registers live in its scope, so they are found by name, not lookup.
inline void RunSystem(const flecs::world& world, const std::string_view name) {
	flecs::entity found;
	world.query_builder<>().with(flecs::System).build().each([&](const flecs::entity e) {
		if (e.name() && std::string_view{e.name().c_str()} == name) {
			found = e;
		}
	});
	ASSERT_TRUE(found) << "no system named " << name;
	world.system(found).run();
}

// The full engine stack on a HeadlessPlatform (no window or GPU), as a Game's tests or the Framework's drive it. The
// setup callback runs once the EngineContext is built: a Game imports its module there
// (`ctx.GetWorld()->import<MyModule>()`), the Framework imports optional modules through `ctx.GetModuleRegistry()`, a
// test registers its scenes. The fixture imports nothing itself, so the order modules and scene types are registered
// in stays the caller's.
//
// Each Step is one fixed_step::RunFrame, the path the app's frame loop takes, so FixedStep systems run on the Ticks
// that Frame's dt is worth. Keys go through the KeyOverride singleton, so the real InputPoll turns them into
// InputState (and RawInput) with its usual rising-edge `pressed`. The fixture owns KeyOverride: each Hold, Release and
// Tap rewrites the whole singleton, replacing any `held` a test set on it directly.
class EngineWorld {
public:
	using Setup = std::function<void(engine::EngineContext&)>;

	// `assetDirectory` is what the platform's AssetDirectory() reports; relative paths are against the working
	// directory. `setup`, when given, runs once with the new context.
	explicit EngineWorld(std::string assetDirectory = ".", const Setup& setup = {}) :
			ctx_(
				std::make_unique<engine::EngineContext>(
					std::make_unique<engine::platform::HeadlessPlatform>(std::move(assetDirectory))
				)
			) {
		if (setup) {
			setup(*ctx_);
		}
	}

	[[nodiscard]] flecs::world& World() const { return *ctx_->GetWorld(); }

	// True when the scene registered under SceneTag is the active one.
	template<typename SceneTag>
	[[nodiscard]] bool IsActive() const {
		const flecs::entity scene = engine::scene::FindScene<SceneTag>(World());
		return scene && scene.template has<engine::scene::Active>();
	}

	// Runs `frames` Frames of `dt` seconds each. A key Tap()ped before the call is released after the first.
	void Step(const int frames = 1, const float dt = kFrameSeconds) {
		for (int frame = 0; frame < frames; ++frame) {
			engine::fixed_step::RunFrame(World(), dt);
			ReleaseTapped();
		}
	}

	// Runs `seconds` of Frames at kFrameSeconds, rounded to whole Frames.
	void StepSeconds(const float seconds) { Step(static_cast<int>(std::lround(seconds / kFrameSeconds))); }

	// Steps one Frame at a time until `done()` holds, checking before each Frame, and returns true. When it still
	// doesn't hold after `maxFrames` Frames, fails the test with a message naming the limit and returns false, so a
	// broken flow fails rather than hangs.
	bool RunUntil(const std::function<bool()>& done, const int maxFrames = 600) {
		for (int frame = 0; frame < maxFrames; ++frame) {
			if (done()) {
				return true;
			}
			Step();
		}
		if (done()) {
			return true;
		}
		ADD_FAILURE() << "EngineWorld::RunUntil: not done after " << maxFrames << " frames";
		return false;
	}

	// Holds `key` (a KeyCode constant) down from the next Frame until Release. InputState reports it `pressed` on that
	// first Frame only. Fails the test for a code with no KeyCode name.
	void Hold(const int key) {
		const std::string_view name = KeyName(key);
		if (!name.empty() && !std::ranges::contains(held_, name)) {
			held_.push_back(name);
			WriteOverride();
		}
	}

	// Lets go of `key` from the next Frame. Releasing a key that isn't held does nothing.
	void Release(const int key) {
		if (std::erase(held_, KeyName(key)) > 0) {
			WriteOverride();
		}
	}

	// Holds `key` for the next Frame only: it is down and `pressed` on that Frame and up on the one after. Tapping the
	// same key on back-to-back Frames reads as one press held for two; Step a Frame between taps. Tapping a key that
	// is already held changes nothing: it stays held until Release.
	void Tap(const int key) {
		const std::string_view name = KeyName(key);
		if (name.empty() || std::ranges::contains(held_, name)) {
			return;
		}
		Hold(key);
		tapped_.push_back(key);
	}

	// The entity at `path` (`"MenuUI::PlayButton"`). Fails the test, naming the path, when there is none.
	[[nodiscard]] flecs::entity Lookup(const char* path) const {
		const flecs::entity found = World().lookup(path);
		if (!found) {
			ADD_FAILURE() << "EngineWorld::Lookup: no entity at '" << path << "'";
		}
		return found;
	}

	// Clicks the button at `path` the way the UI system does: its OnClick runs inside a deferred frame, so a scene
	// switch it triggers (which destroys the button and the OnClick running) lands after the callback returns. Fails
	// the test when there is no such entity or it has no OnClick.
	void Click(const char* path) const {
		const flecs::entity button = Lookup(path);
		if (!button) {
			return;
		}
		const auto* onClick = button.try_get<engine::ui::OnClick>();
		if (onClick == nullptr || !onClick->callback) {
			ADD_FAILURE() << "EngineWorld::Click: '" << path << "' has no OnClick";
			return;
		}
		World().defer_begin();
		onClick->callback(button);
		World().defer_end();
	}

private:
	// The KeyCode name KeyOverride spells `key` with, or empty (and a test failure) when it has none.
	static std::string_view KeyName(const int key) {
		const auto names = engine::input::KeyNames();
		const auto found = std::ranges::find(names, key, &engine::input::KeyName::code);
		if (found == names.end()) {
			ADD_FAILURE() << "EngineWorld: key code " << key << " has no KeyCode name";
			return {};
		}
		return found->name;
	}

	void WriteOverride() const {
		std::string held;
		for (const std::string_view name : held_) {
			held += held.empty() ? "" : " ";
			held += name;
		}
		World().set<engine::input::KeyOverride>({.held = std::move(held)});
	}

	void ReleaseTapped() {
		for (const int key : tapped_) {
			Release(key);
		}
		tapped_.clear();
	}

	std::unique_ptr<engine::EngineContext> ctx_;
	std::vector<std::string_view> held_; // KeyCode names, in the order they went down
	std::vector<int> tapped_;            // keys Tap() holds for the next Frame only
};

} // namespace test_support
