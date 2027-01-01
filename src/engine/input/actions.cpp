#include "actions.hpp"

#include <algorithm>
#include <array>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>

#include <nlohmann/json.hpp>

#include "action_json.hpp"
#include "engine/core/core.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/scripting/scripting.hpp"

namespace engine::input {

namespace {

// The parent of every Action entity, from the root whatever scope the caller is in.
constexpr auto kActionsScope = "::engine::input::actions";

constexpr std::array kKindNames{
	std::pair{std::string_view{"button"}, ActionKind::Button},
	std::pair{std::string_view{"axis1d"}, ActionKind::Axis1D},
	std::pair{std::string_view{"axis2d"}, ActionKind::Axis2D},
};

constexpr std::array kMagnitudeNames{
	std::pair{std::string_view{"clamp"}, ActionMagnitude::Clamp},
	std::pair{std::string_view{"normalize"}, ActionMagnitude::Normalize},
	std::pair{std::string_view{"raw"}, ActionMagnitude::Raw},
};

// The Bindings the asset gave an Action, for ResetBindings.
struct DefaultBindings {
	ActionBindings defaults;
};

// The enum value `value` (a JSON string) names in `names`, or nullopt.
template<typename Names>
auto FromName(const Names& names, const nlohmann::json& value) -> std::optional<decltype(names[0].second)> {
	for (const auto& [name, constant] : names) {
		if (value.is_string() && value.get_ref<const std::string&>() == name) {
			return constant;
		}
	}
	return std::nullopt;
}

bool Fits(const ActionKind kind, const Binding& binding) {
	switch (kind) {
	case ActionKind::Axis1D: return std::holds_alternative<Axis1DBinding>(binding);
	case ActionKind::Axis2D: return std::holds_alternative<Axis2DBinding>(binding);
	case ActionKind::Button: break;
	}
	return std::holds_alternative<KeyBinding>(binding) || std::holds_alternative<MouseBinding>(binding);
}

void DropMisfits(const flecs::world& world, const std::string_view name, const ActionKind kind, ActionBindings& list) {
	const auto dropped = std::erase_if(list.bindings, [kind](const Binding& binding) { return !Fits(kind, binding); });
	if (dropped > 0) {
		ecs::Log(world).warn("[InputModule] Action '{}': {} Bindings don't fit its kind; skipped", name, dropped);
	}
}

// Enqueued, not emitted: observers may change the world, which is read-only while ActionEvaluate runs.
template<typename Event>
void RaiseActionEvent(const flecs::world& stage, const flecs::entity action) {
	stage.event<Event>().template id<Action>().entity(action).enqueue();
}

// The Action's entity, logging when there is none.
flecs::entity RequireAction(const flecs::world& world, const std::string_view name) {
	const flecs::entity action = FindAction(world, name);
	if (!action) {
		ecs::Log(world).warn("[InputModule] No Action named '{}' in the Action Map", name);
	}
	return action;
}

// How far each direction is pushed, 0 to 1. Bindings combine by max, so two keys for one direction don't add up.
struct Directions {
	float up{0.0F};
	float down{0.0F};
	float left{0.0F};
	float right{0.0F};
};

bool IsButtonDown(const MouseState& mouse, const MouseButton button) {
	switch (button) {
	case MouseButton::Right: return mouse.right.state;
	case MouseButton::Middle: return mouse.middle.state;
	case MouseButton::Left: break;
	}
	return mouse.left.state;
}

// What an Action's Bindings say this Frame.
ActionOverride EvaluateBindings(const Action& action, const ActionBindings& list, const InputState& input) {
	bool held = false;
	Directions push;
	const auto raise = [&input](float& direction, const int key) {
		direction = std::max(direction, input.IsKeyDown(key) ? 1.0F : 0.0F);
	};
	for (const auto& binding : list.bindings) {
		std::visit(
			[&]<typename T>(const T& b) {
				if constexpr (std::is_same_v<T, KeyBinding>) {
					held = held || input.IsKeyDown(b.key);
				}
				else if constexpr (std::is_same_v<T, MouseBinding>) {
					held = held || IsButtonDown(input.mouse, b.button);
				}
				else if constexpr (std::is_same_v<T, Axis1DBinding>) {
					raise(push.left, b.negative);
					raise(push.right, b.positive);
				}
				else {
					raise(push.up, b.up);
					raise(push.down, b.down);
					raise(push.left, b.left);
					raise(push.right, b.right);
				}
			},
			binding
		);
	}
	if (action.kind == ActionKind::Button) {
		return {.down = held};
	}

	glm::vec2 axis{push.right - push.left, push.up - push.down};
	const float length = glm::length(axis);
	const bool rescale = (action.magnitude == ActionMagnitude::Clamp && length > 1.0F)
						 || (action.magnitude == ActionMagnitude::Normalize && length > 0.0F);
	if (rescale) {
		axis /= length;
	}
	return {.down = length > 0.0F, .axis = axis};
}

// Reads one Action of the asset and creates its entity.
void CreateAction(
	const flecs::world& world,
	const std::string_view file,
	const std::string& name,
	const nlohmann::json& entry
) {
	auto log = ecs::Log(world);
	// The name is one step of an entity path, which C++ separates with "::" and the Remote API with ".".
	if (name.empty() || name.find_first_of(".:") != std::string::npos) {
		log.warn("[InputModule] '{}': Action name '{}' is empty or has a '.' or ':'; skipped", file, name);
		return;
	}
	const auto kind = entry.contains("kind") ? FromName(kKindNames, entry.at("kind")) : std::nullopt;
	if (!kind) {
		log.warn("[InputModule] '{}': Action '{}' needs a kind of button, axis1d or axis2d; skipped", file, name);
		return;
	}
	Action action{.kind = *kind};
	if (entry.contains("magnitude")) {
		const auto magnitude = FromName(kMagnitudeNames, entry.at("magnitude"));
		if (!magnitude) {
			log.warn(
				"[InputModule] '{}': Action '{}' has unknown magnitude {} (use clamp, normalize or raw); using clamp",
				file,
				name,
				entry.at("magnitude").dump()
			);
		}
		action.magnitude = magnitude.value_or(ActionMagnitude::Clamp);
	}

	std::vector<std::string> problems;
	ActionBindings bindings = ParseBindings(entry.value("bindings", nlohmann::json::array()), problems);
	for (const auto& problem : problems) {
		log.warn("[InputModule] '{}': Action '{}': {}; skipped", file, name, problem);
	}
	DropMisfits(world, name, action.kind, bindings);

	world.entity()
		.child_of(world.lookup(kActionsScope))
		.set_name(name.c_str())
		.set<Action>(action)
		.set<DefaultBindings>({.defaults = bindings})
		.set<ActionBindings>(std::move(bindings))
		.set<ActionValue>({});
}

// GetAction(name) hands a script a copy of the Action's value.
void RegisterActionScriptGlobals(const flecs::world& world) {
	using scripting::ScriptValueType;
	scripting::RegisterValueTypeForScripts(world, world.component<ActionValue>());
	scripting::RegisterGlobalFunctionForScripts(
		world,
		scripting::ScriptMethodSignature{
			.name = "GetAction",
			.return_type = ScriptValueType::MakeObject(world.component<ActionValue>()),
			.params = {{.type = ScriptValueType::MakeString(), .by_reference = true, .name = "name"}},
		},
		[](scripting::IScriptCallContext& ctx, const flecs::world& w) {
			new (ctx.GetReturnObjectLocation()) ActionValue{GetAction(w, ctx.GetArgString(0))};
		}
	);
}

} // namespace

bool LoadActions(const flecs::world& world, const std::string_view path) {
	const std::string file = core::ResolvePath(world.get<core::AssetRoot>(), path);
	const auto doc = core::LoadJsonFile(file, "InputModule");
	if (!doc) {
		return false;
	}
	const auto actions = doc->find("actions");
	if (actions == doc->end() || !actions->is_object()) {
		ecs::Log(world).error("[InputModule] '{}' has no 'actions' object", file);
		return false;
	}
	world.delete_with(flecs::ChildOf, world.lookup(kActionsScope));
	for (const auto& [name, entry] : actions->items()) {
		CreateAction(world, file, name, entry);
	}
	return true;
}

flecs::entity FindAction(const flecs::world& world, const std::string_view name) {
	const flecs::entity found = world.lookup(kActionsScope).lookup(std::string{name}.c_str());
	return found && found.has<Action>() ? found : flecs::entity{};
}

ActionValue GetAction(const flecs::world& world, const std::string_view name) {
	const flecs::entity action = RequireAction(world, name);
	return action ? action.get<ActionValue>() : ActionValue{};
}

bool SetBindings(const flecs::world& world, const std::string_view name, ActionBindings bindings) {
	const flecs::entity action = RequireAction(world, name);
	if (!action) {
		return false;
	}
	DropMisfits(world, name, action.get<Action>().kind, bindings);
	action.set<ActionBindings>(std::move(bindings));
	return true;
}

bool ResetBindings(const flecs::world& world, const std::string_view name) {
	const flecs::entity action = RequireAction(world, name);
	if (!action) {
		return false;
	}
	action.set<ActionBindings>(ActionBindings{action.get<DefaultBindings>().defaults});
	return true;
}

ActionMapBindings GetMapBindings(const flecs::world& world) {
	ActionMapBindings map;
	world.lookup(kActionsScope).children([&map](const flecs::entity action) {
		if (const auto* bindings = action.try_get<ActionBindings>()) {
			map.actions[action.name().c_str()] = *bindings;
		}
	});
	return map;
}

void SetMapBindings(const flecs::world& world, const ActionMapBindings& map) {
	for (const auto& [name, bindings] : map.actions) {
		SetBindings(world, name, bindings);
	}
}

void RegisterActions(const flecs::world& world) {
	world.component<ActionKind>()
		.constant("Button", ActionKind::Button)
		.constant("Axis1D", ActionKind::Axis1D)
		.constant("Axis2D", ActionKind::Axis2D);
	world.component<ActionMagnitude>()
		.constant("Clamp", ActionMagnitude::Clamp)
		.constant("Normalize", ActionMagnitude::Normalize)
		.constant("Raw", ActionMagnitude::Raw);
	world.component<Action>().member<ActionKind>("kind").member<ActionMagnitude>("magnitude");
	world.component<ActionValue>()
		.member<bool>("down")
		.member<bool>("pressed")
		.member<bool>("released")
		.member<glm::vec2>("axis");
	world.component<ActionOverride>().member<bool>("down").member<glm::vec2>("axis");
	world.component<ActionPressed>();
	world.component<ActionReleased>();
	world.component<ActionBindings>();
	world.component<DefaultBindings>();
	world.entity(kActionsScope);

	RegisterActionScriptGlobals(world);

	// === SYSTEM: Evaluate every Action once per Frame ===
	// A FrameSample system in InputPoll's phase, registered after it, so it reads this Frame's gated InputState, runs
	// paused or not, and every Tick sees the result. Each run rewrites `pressed` and `released`, so they last one Frame.
	world.system<const Action, const ActionBindings, const ActionOverride*, ActionValue>("ActionEvaluate")
		.kind(flecs::OnLoad)
		.each([](const flecs::iter& it,
				 const size_t i,
				 const Action& action,
				 const ActionBindings& bindings,
				 const ActionOverride* actionOverride,
				 ActionValue& value) {
			const auto [down, axis] = actionOverride != nullptr
										  ? *actionOverride
										  : EvaluateBindings(action, bindings, it.stage().get<InputState>());
			value = {.down = down, .pressed = down && !value.down, .released = !down && value.down, .axis = axis};
			if (value.pressed) {
				RaiseActionEvent<ActionPressed>(it.stage(), it.entity(i));
			}
			else if (value.released) {
				RaiseActionEvent<ActionReleased>(it.stage(), it.entity(i));
			}
		})
		.add<ecs::FrameSample>();
}

} // namespace engine::input
