#include "shadows_scene.hpp"

#include <array>
#include <format>
#include <string>
#include <utility>

#include <glm/glm.hpp>

#include "engine/engine.hpp"
#include "title_scene.hpp"

using namespace engine;

namespace game {

namespace {

constexpr float kHandSpeed = 2.0F; // meters per second

constexpr std::array<std::pair<int, int>, 4> kViewKeys{{
	{input::KeyCode::Key1, 1},
	{input::KeyCode::Key2, 2},
	{input::KeyCode::Key3, 3},
	{input::KeyCode::Key4, 4},
}};

} // namespace

void ShadowsScene::Load(flecs::world& world) {
	sceneRoot_ = world.entity("ShadowsSceneRoot");
	level::LoadLevel(world, assets::ResolveAsset(world, "levels/shadows_demo.level.json"), sceneRoot_);
}

void ShadowsScene::ShowView(const flecs::world& world, const int view) const {
	const auto copy = [&](const std::string& from, const char* to) {
		const auto source = sceneRoot_.lookup(from.c_str());
		const auto target = sceneRoot_.lookup(to);
		if (source && target) world.entity(target).set<spatial::Transform>(source.get<spatial::Transform>());
	};
	copy(std::format("View{}", view), "Camera");
	copy(std::format("View{}Aim", view), "Focus");
}

void ShadowsScene::HandleInput(const flecs::world& world, const input::InputState& input) {
	if (input.keys[input::KeyCode::Escape].pressed) {
		scene::ActivateScene<TitleSceneTag>(world);
		return;
	}
	if (input.keys[input::KeyCode::P].pressed) {
		if (world.has<scene::Paused>()) {
			world.remove<scene::Paused>();
		}
		else {
			world.add<scene::Paused>();
		}
	}
	for (const auto& [key, view] : kViewKeys) {
		if (input.keys[key].pressed) ShowView(world, view);
	}
}

// Here and not in a script, since scripts stop while paused.
void ShadowsScene::Tick(const flecs::world& world, const float deltaTime) {
	const auto& keys = world.get<input::InputState>().keys;
	const auto axis = [&](const int less, const int more) {
		return static_cast<float>(keys[more].current) - static_cast<float>(keys[less].current);
	};
	const glm::vec3 move{
		axis(input::KeyCode::Left, input::KeyCode::Right),
		0.0F,
		axis(input::KeyCode::Up, input::KeyCode::Down),
	};
	const auto hand = sceneRoot_.lookup("HandCaster");
	if (move == glm::vec3{0.0F} || !hand) return;
	auto at = hand.get<spatial::Transform>();
	at.position += move * kHandSpeed * deltaTime;
	world.entity(hand).set<spatial::Transform>(at);
}

void ShadowsScene::DrawUI(const flecs::world& world, const input::InputState&, ui::UIDrawList& list) {
	list.PushRect({.x = 8.0F, .y = 8.0F, .w = 780.0F, .h = 56.0F}, core::colors::PanelBg);
	list.PushText(
		world.has<scene::Paused>() ? "Shadows (paused)" : "Shadows",
		16.0F,
		14.0F,
		20.0F,
		core::colors::Title
	);
	list.PushText(
		"P: pause   Arrows: move the pink caster, paused or not   1: all   2: sun   3: spot light   4: point light   "
		"Esc: back",
		16.0F,
		40.0F,
		16.0F,
		core::colors::Text
	);
}

void ShadowsScene::Unload(flecs::world& world) {
	if (sceneRoot_) {
		sceneRoot_.destruct();
		sceneRoot_ = flecs::entity{};
	}
	world.remove<scene::Paused>();
}

} // namespace game
