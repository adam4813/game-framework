#pragma once

#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <flecs.h>

#include <glm/glm.hpp>
#include <nlohmann/json_fwd.hpp>

#include "input_components.hpp"

namespace engine::input {

// === The Action Map: named Actions driven by rebindable Bindings (README, "Action Map") ===

enum class ActionKind {
	Button,
	Axis1D,
	Axis2D,
};

// How an Axis2D Action's combined vector is scaled.
enum class ActionMagnitude {
	Clamp,     // length at most 1
	Normalize, // length exactly 1 when nonzero
	Raw,       // as combined: a diagonal is about 1.41 long
};

// How often a held Action is `pressed`.
enum class ActionTrigger {
	Single, // once, on the Frame it goes down
	Repeat, // then again after `repeat_delay`, and every `repeat_interval` while it is held
};

// What an Action is, as its asset declares it. On every Action entity.
struct Action {
	ActionKind kind{ActionKind::Button};
	ActionMagnitude magnitude{ActionMagnitude::Clamp}; // Axis2D only
	ActionTrigger trigger{ActionTrigger::Single};
	float repeat_delay{0.4F};     // seconds from the press to the first repeat
	float repeat_interval{0.06F}; // seconds between repeats
	// Reads the input before UICapture takes the UI's share of it: for what the UI itself acts on. Engine Actions only.
	bool before_ui{false};
};

// An Action's value this Frame, written once per Frame by ActionEvaluate. `down` is a held Button or a nonzero axis.
struct ActionValue {
	bool down{false};
	bool pressed{false};  // went down this Frame, or repeated (ActionTrigger::Repeat)
	bool released{false}; // went up this Frame
	// Axis1D uses x. Axis2D: right is +x, up is +y. Zero for a Button. Keys give a level, -1 to 1, held until released;
	// mouse motion and the wheel add the amount moved this Frame, which has no limit.
	glm::vec2 axis{0.0F};
};

// While an Action entity has one, it replaces what the Bindings say: `down` and `axis` are taken as given (`axis`
// doesn't imply `down`), and the Action's `pressed`/`released` follow changes in `down`. For tests and the Remote API.
struct ActionOverride {
	bool down{false};
	glm::vec2 axis{0.0F};
};

// Events raised on an Action's entity, under the id of its Action component, on each Frame its `pressed` or `released` is
// set, repeats included. They are enqueued: observers run once every Action of the Frame is evaluated, before the Ticks, and may change the
// world. README, "Reacting to an Action", shows how to observe one Action or all of them.
struct ActionPressed {};
struct ActionReleased {};

// The engine's own Actions, in every Action Map. A Game rebinds one like its own, or gives it other Bindings in its
// asset; what the Action is stays the engine's.
inline constexpr std::string_view kDebugDrawAction = "debug_draw"; // toggles the debug overlays (physics, paths): F3
inline constexpr std::string_view kUiClickAction = "ui_click";     // presses what is under the pointer: left button
inline constexpr std::string_view kUiScrollAction = "ui_scroll";   // scrolls the list under the pointer: wheel

enum class MouseButton {
	Left,
	Right,
	Middle,
};

// A mouse movement that drives an axis, by the amount moved this Frame.
enum class MouseAxis {
	Motion,       // the cursor's movement in window pixels, whatever the Canvas scale: for looking around
	CanvasMotion, // the same in Canvas pixels: for dragging something drawn there
	Wheel,        // notches scrolled, up is positive; an Axis1D takes the vertical ones
};

// The Binding types. Keys are KeyCode constants; an axis direction left at Unknown has no key.
struct KeyBinding {
	int key{KeyCode::Unknown};
	bool operator==(const KeyBinding&) const = default;
};
struct MouseBinding {
	MouseButton button{MouseButton::Left};
	bool operator==(const MouseBinding&) const = default;
};
struct MouseAxisBinding {
	MouseAxis axis{MouseAxis::Motion};
	float scale{1.0F}; // what one pixel or notch adds to the axis
	bool operator==(const MouseAxisBinding&) const = default;
};
struct Axis1DBinding {
	int negative{KeyCode::Unknown};
	int positive{KeyCode::Unknown};
	bool operator==(const Axis1DBinding&) const = default;
};
struct Axis2DBinding {
	int up{KeyCode::Unknown};
	int down{KeyCode::Unknown};
	int left{KeyCode::Unknown};
	int right{KeyCode::Unknown};
	bool operator==(const Axis2DBinding&) const = default;
};
// A Button takes key and mouse button Bindings. An axis takes the key Binding of its own kind and mouse axes, an Axis1D
// only the wheel.
using Binding = std::variant<KeyBinding, MouseBinding, MouseAxisBinding, Axis1DBinding, Axis2DBinding>;

// The Bindings that drive one Action. On every Action entity; change them with SetBindings.
struct ActionBindings {
	std::vector<Binding> bindings;
	bool operator==(const ActionBindings&) const = default;
};

// The Bindings of every Action in the map, by Action name: what a Game saves to keep the player's remapping.
struct ActionMapBindings {
	std::map<std::string, ActionBindings> actions;
	bool operator==(const ActionMapBindings&) const = default;
};

// JSON in the asset's shape: a Binding list is the asset's `bindings` array, and the map is the asset with each Action's
// `bindings` only. Reading never throws on bad content: an entry that can't be read is logged and skipped.
void to_json(nlohmann::json& j, const ActionBindings& bindings);
void from_json(const nlohmann::json& j, ActionBindings& bindings);
void to_json(nlohmann::json& j, const ActionMapBindings& map);
void from_json(const nlohmann::json& j, ActionMapBindings& map);

// Loads the Game's Action Map from the JSON asset at `path` (under the AssetRoot), replacing any map loaded before. Each
// Action becomes the entity `engine::input::actions::<name>`. An entry named after an engine Action only gives it
// Bindings. An entry that can't be read is logged and skipped.
// Returns false, leaving the current map alone, when the file can't be read or has no `actions` object.
// Precondition: `world` is the real world, not a stage (call it from a module constructor or a scene's Load).
bool LoadActions(const flecs::world& world, std::string_view path);

// The Action's entity, or a null entity when the map has no such Action.
[[nodiscard]] flecs::entity FindAction(const flecs::world& world, std::string_view name);

// The Action's value this Frame. An unknown name is logged and reads as an Action at rest.
[[nodiscard]] ActionValue GetAction(const flecs::world& world, std::string_view name);

// Replaces an Action's Bindings, from the next Frame. A Binding that doesn't fit the Action's kind is logged and
// dropped; an empty list leaves the Action unbound. Returns false, logged, for an unknown name.
bool SetBindings(const flecs::world& world, std::string_view name, ActionBindings bindings);

// Puts an Action's Bindings back to the asset's, from the next Frame. Returns false, logged, for an unknown name.
bool ResetBindings(const flecs::world& world, std::string_view name);

// Every Action's current Bindings.
[[nodiscard]] ActionMapBindings GetMapBindings(const flecs::world& world);

// SetBindings for each Action `map` names. Actions it doesn't name keep their Bindings, and a name the map no longer
// has is logged and skipped, so an old save still loads.
void SetMapBindings(const flecs::world& world, const ActionMapBindings& map);

// Registers the Action components, the actions scope, ActionEvaluate and the script binding. InputModule's constructor
// calls it right after it registers InputPoll, which ActionEvaluate must follow.
void RegisterActions(const flecs::world& world);

} // namespace engine::input
