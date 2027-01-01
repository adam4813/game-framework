#include "scene_list.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <tuple>
#include <utility>

using namespace engine;

namespace game {

namespace {

constexpr float kRowHeight = 44.0F;
constexpr float kRowSpacing = 6.0F;
constexpr float kDescriptionHeight = 24.0F;

// A held direction moves again after the delay, then at every interval.
constexpr float kRepeatDelay = 0.4F;
constexpr float kRepeatInterval = 0.06F;

constexpr const char* kListName = "SceneList";
constexpr const char* kRowsName = "Rows";
constexpr const char* kDescriptionName = "SceneDescription";

void StyleRow(ui::Button& button, const bool selected) {
	button.normal = selected ? core::colors::Accent : core::colors::Panel;
	button.border_color = selected ? core::colors::Title : core::colors::Border;
	button.border_thickness = selected ? 4.0F : 2.0F;
}

flecs::entity FindRow(const flecs::entity list, const SceneListEntry& entry) {
	const flecs::entity rows = list.lookup(kRowsName);
	return rows ? rows.lookup(SceneListButtonName(entry.name).c_str()) : flecs::entity{};
}

// Scrolls the least that brings the whole row into the viewport. Both rects are in unscrolled space.
void ScrollIntoView(ui::ScrollRect& scroll, const core::Rect& viewport, const core::Rect& row) {
	const float top = row.y - viewport.y;
	const float bottom = top + row.h;
	scroll.scroll.y = std::min(scroll.scroll.y, top);
	scroll.scroll.y = std::max(scroll.scroll.y, bottom - viewport.h);
}

// The rows to move this Frame: one when `direction` (-1, 0 or 1) starts, then more as it repeats.
int RepeatedStep(SceneListSelection& selection, const int direction, const float dt) {
	if (direction != selection.held_step) {
		selection.held_step = direction;
		selection.repeat_in = kRepeatDelay;
		return direction;
	}
	selection.repeat_in -= dt;
	if (direction == 0 || selection.repeat_in > 0.0F) return 0;
	selection.repeat_in = kRepeatInterval;
	return direction;
}

} // namespace

void RegisterSceneList(const flecs::world& world) {
	world.component<SceneList>();
	world.component<SceneListSelection>().member<int>("row").member<int>("held_step").member<float>("repeat_in");
	world.set<SceneList>({});
}

std::string SceneListButtonName(const std::string& name) {
	std::string result;
	std::ranges::copy_if(name, std::back_inserter(result), [](const unsigned char c) { return std::isalnum(c) != 0; });
	return result.empty() ? result : result + "Button";
}

void AddToSceneList(const flecs::world& world, SceneListEntry entry) {
	auto& entries = world.get_mut<SceneList>().entries;
	const std::string button = SceneListButtonName(entry.name);
	const bool taken = std::ranges::any_of(entries, [&](const SceneListEntry& other) {
		return SceneListButtonName(other.name) == button;
	});
	if (button.empty() || taken) {
		ecs::Log(world).error("[SceneList] '{}' needs a name no other entry has; not listed", entry.name);
		return;
	}
	entries.push_back(std::move(entry));
}

void BuildSceneList(const flecs::world& world, const flecs::entity parent, const core::Rect rect) {
	const auto& entries = world.get<SceneList>().entries;
	const ui::ScrollRect scroll{};
	const auto list =
		ui::CreateScrollRect(world, rect, scroll).child_of(parent).set_name(kListName).set<SceneListSelection>({});
	const auto rows = ui::CreateStack(
						  world,
						  {.x = rect.x, .y = rect.y, .w = rect.w - scroll.scrollbar_thickness, .h = 0.0F},
						  {.direction = ui::StackDirection::Vertical, .spacing = kRowSpacing, .padding = kRowSpacing}
	)
						  .child_of(list)
						  .set_name(kRowsName);
	for (const SceneListEntry& entry : entries) {
		const auto button = ui::CreateButton(
								world,
								{.h = kRowHeight},
								entry.name,
								[activate = entry.activate](const flecs::entity e) {
									if (activate) activate(e.world());
								}
		)
								.child_of(rows)
								.set_name(SceneListButtonName(entry.name).c_str());
		StyleRow(button.get_mut<ui::Button>(), &entry == &entries.front());
	}

	std::ignore = ui::CreateLabel(
					  world,
					  {.x = rect.x, .y = rect.y + rect.h + 4.0F, .w = rect.w, .h = kDescriptionHeight},
					  entries.empty() ? std::string{} : entries.front().description,
					  16.0F
	)
					  .child_of(parent)
					  .set_name(kDescriptionName);
}

void HandleSceneListInput(const flecs::world& world, const flecs::entity parent) {
	if (world.get<ui::UIModalState>().any_open || world.get<ui::UIFocus>().focused.is_alive()) return;
	const auto& entries = world.get<SceneList>().entries;
	const flecs::entity list = world.entity(parent).lookup(kListName);
	if (!list || entries.empty()) return;

	auto& selection = list.get_mut<SceneListSelection>();
	const auto direction = static_cast<int>(input::GetAction(world, "list_move").axis.x);
	const int step = RepeatedStep(selection, direction, world.delta_time());
	int& selected = selection.row;
	if (step != 0) {
		// An entry added since the title scene loaded has no row yet.
		const int next = std::clamp(selected + step, 0, static_cast<int>(entries.size()) - 1);
		if (const flecs::entity row = FindRow(list, entries[next])) {
			if (const flecs::entity old = FindRow(list, entries[selected])) StyleRow(old.get_mut<ui::Button>(), false);
			StyleRow(row.get_mut<ui::Button>(), true);
			selected = next;
			ScrollIntoView(list.get_mut<ui::ScrollRect>(), list.get<ui::UIRect>().rect, row.get<ui::UIRect>().rect);
			world.entity(parent).lookup(kDescriptionName).get_mut<ui::Label>().text = entries[next].description;
		}
	}
	if (input::GetAction(world, "list_open").pressed) {
		// A click request, so the row also plays its click sound.
		if (const flecs::entity row = FindRow(list, entries[selected])) row.add<ui::UIClickRequest>();
	}
}

} // namespace game
