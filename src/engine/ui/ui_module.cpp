#include "ui_module.hpp"

#include <memory>
#include <string>
#include <vector>

#include <flecs.h>
#include <glm/glm.hpp>

#include "engine/assets/assets.hpp"
#include "engine/draw2d/draw2d.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/scripting/scripting.hpp"
#include "ui_binding.hpp"
#include "ui_components.hpp"
#include "ui_events.hpp"
#include "ui_json.hpp"
#include "ui_scripting.hpp"
#include "ui_systems.hpp"

namespace engine::ui {

namespace {

// The UI's texture Asset Roles, each with its Get<name> / Set<name> script methods.
template<typename Role>
void RegisterTextureRole(const flecs::world& world, const std::string& name) {
	assets::RegisterAssetRole<Role>(world);
	assets::RegisterAssetRoleForScripts<Role>(world, name);
}

void RegisterTextureRoles(const flecs::world& world) {
	RegisterTextureRole<PanelTexture>(world, "PanelTexture");
	RegisterTextureRole<ImageTexture>(world, "ImageTexture");
	RegisterTextureRole<ButtonTexture>(world, "ButtonTexture");
	RegisterTextureRole<ButtonIcon>(world, "ButtonIcon");
}

} // namespace

UIModule::UIModule(const flecs::world& world) {
	// (1) Singletons.
	world.component<draw2d::DrawList>();
	world.set<draw2d::DrawList>({});
	world.component<UIConfig>();
	world.set<UIConfig>({});
	RegisterTextureRoles(world);
	world.component<UIModalState>();
	world.set<UIModalState>({});
	world.component<UIFocus>();
	world.set<UIFocus>({});
	world.component<UIPointer>()
		.member<glm::vec2>("position")
		.member<bool>("down")
		.member<bool>("pressed")
		.member<glm::vec2>("scroll");
	world.set<UIPointer>({});

	// (2) Reflection — expose the plain-data components in the Flecs Explorer. core::Rect is
	// registered here (it has no other Flecs home) so UIRect can reference it as a member type.
	world.component<core::Rect>().member<float>("x").member<float>("y").member<float>("w").member<float>("h");
	// Bringing OrderedChildren keeps an element's children in the order they were added: children() otherwise groups
	// them by archetype, so siblings would paint and stack in the wrong order. A parent that already holds children of
	// several archetypes when it gets UIRect keeps those in archetype order; the ones added afterward follow in order.
	world.component<UIRect>().member<core::Rect>("rect").add(flecs::With, flecs::OrderedChildren);
	world.component<UIElement>().member<int>("z_index").member<bool>("visible");
	world.component<NineSlice>()
		.member<float>("left")
		.member<float>("top")
		.member<float>("right")
		.member<float>("bottom")
		.member<bool>("tile");
	world.component<Panel>()
		.member<core::Rgba>("color")
		.member<core::Rgba>("border_color")
		.member<float>("border_thickness")
		.member<float>("roundness")
		.member<NineSlice>("nine_slice");
	auto fill_mode = world.component<FillMode>();
	for (const auto& entry : kFillModeNames) {
		fill_mode.constant(std::string{entry.name}.c_str(), entry.mode);
	}
	auto fit_mode = world.component<FitMode>();
	for (const auto& entry : kFitModeNames) {
		fit_mode.constant(std::string{entry.name}.c_str(), entry.mode);
	}
	world.component<Image>()
		.member<FitMode>("fit")
		.member<core::Rect>("source")
		.member<core::Rgba>("tint")
		.member<float>("fill")
		.member<FillMode>("fill_mode")
		.member<core::Rgba>("overlay_color");
	world.component<TextAlign>()
		.constant("Left", TextAlign::Left)
		.constant("Center", TextAlign::Center)
		.constant("Right", TextAlign::Right);
	scripting::RegisterEnumConstantsForScripts<TextAlign>(
		world,
		"TextAlign",
		{{"Left", TextAlign::Left}, {"Center", TextAlign::Center}, {"Right", TextAlign::Right}}
	);
	world.component<StackDirection>()
		.constant("Vertical", StackDirection::Vertical)
		.constant("Horizontal", StackDirection::Horizontal);
	scripting::RegisterEnumConstantsForScripts<StackDirection>(
		world,
		"StackDirection",
		{{"Vertical", StackDirection::Vertical}, {"Horizontal", StackDirection::Horizontal}}
	);
	// The JSON loader still parses `align` from a string (ParseAlign); the member is reflected for scripts and REST.
	world.component<Label>()
		.member(&Label::text, "text")
		.member(&Label::align, "align")
		.member(&Label::font_size, "font_size")
		.member(&Label::color, "color")
		.member(&Label::outline, "outline")
		.member(&Label::outline_color, "outline_color");
	auto icon_placement = world.component<IconPlacement>();
	for (const auto& entry : kIconPlacementNames) {
		icon_placement.constant(std::string{entry.name}.c_str(), entry.placement);
	}
	world.component<Button>()
		.member(&Button::label, "label")
		.member(&Button::font_size, "font_size")
		.member(&Button::normal, "normal")
		.member(&Button::hover, "hover")
		.member(&Button::pressed_color, "pressed_color")
		.member(&Button::border_color, "border_color")
		.member(&Button::text_color, "text_color")
		.member(&Button::roundness, "roundness")
		.member(&Button::border_thickness, "border_thickness")
		.member(&Button::nine_slice, "nine_slice")
		.member(&Button::icon, "icon")
		.member(&Button::icon_placement, "icon_placement")
		.member(&Button::hovered, "hovered")
		.member(&Button::pressed, "pressed")
		.member(&Button::clicked, "clicked");
	world.component<Slider>()
		.member(&Slider::value, "value")
		.member(&Slider::min, "min")
		.member(&Slider::max, "max")
		.member(&Slider::step, "step")
		.member(&Slider::hovered, "hovered")
		.member(&Slider::dragging, "dragging");
	world.component<ProgressBar>()
		.member<float>("value")
		.member<float>("min")
		.member<float>("max")
		.member<core::Rgba>("fill_color")
		.member<core::Rgba>("track_color")
		.member<core::Rgba>("border_color")
		.member<float>("border_thickness")
		.member<float>("roundness");
	world.component<Spinner>()
		.member<core::Rgba>("color")
		.member<float>("radius")
		.member<float>("dot_radius")
		.member<int>("dots")
		.member<float>("speed")
		.member<float>("phase");
	world.component<Stack>()
		.member(&Stack::direction, "direction")
		.member(&Stack::spacing, "spacing")
		.member(&Stack::padding, "padding")
		.member(&Stack::stretch, "stretch");
	world.component<UIAnchor>().member<glm::vec2>("anchor").member<glm::vec2>("pivot").member<glm::vec2>("offset");
	world.component<ScrollRect>()
		.member<glm::vec2>("scroll")
		.member<glm::vec2>("content_size")
		.member<bool>("vertical")
		.member<bool>("horizontal")
		.member<float>("scrollbar_thickness")
		.member<float>("wheel_speed")
		.member<core::Rgba>("track_color")
		.member<core::Rgba>("thumb_color")
		.member<bool>("dragging_v")
		.member<bool>("dragging_h");
	world.component<Modal>()
		.member<bool>("open")
		.member<core::Rgba>("backdrop_color")
		.member<bool>("close_on_backdrop");
	world.component<Checkbox>()
		.member(&Checkbox::checked, "checked")
		.member(&Checkbox::label, "label")
		.member(&Checkbox::font_size, "font_size")
		.member(&Checkbox::box_size, "box_size")
		.member(&Checkbox::box_color, "box_color")
		.member(&Checkbox::check_color, "check_color")
		.member(&Checkbox::border_color, "border_color")
		.member(&Checkbox::text_color, "text_color")
		.member(&Checkbox::roundness, "roundness")
		.member(&Checkbox::hovered, "hovered");
	world.component<Radio>()
		.member(&Radio::group, "group")
		.member(&Radio::value, "value")
		.member(&Radio::selected, "selected")
		.member(&Radio::label, "label")
		.member(&Radio::font_size, "font_size")
		.member(&Radio::radius, "radius")
		.member(&Radio::circle_color, "circle_color")
		.member(&Radio::dot_color, "dot_color")
		.member(&Radio::border_color, "border_color")
		.member(&Radio::text_color, "text_color")
		.member(&Radio::hovered, "hovered");
	world.component<TextInput>()
		.member(&TextInput::text, "text")
		.member(&TextInput::placeholder, "placeholder")
		.member(&TextInput::max_length, "max_length")
		.member(&TextInput::font_size, "font_size")
		.member(&TextInput::bg_color, "bg_color")
		.member(&TextInput::border_color, "border_color")
		.member(&TextInput::focus_border_color, "focus_border_color")
		.member(&TextInput::text_color, "text_color")
		.member(&TextInput::placeholder_color, "placeholder_color")
		.member(&TextInput::caret_color, "caret_color")
		.member(&TextInput::roundness, "roundness")
		.member(&TextInput::hovered, "hovered")
		.member(&TextInput::caret_blink, "caret_blink");
	world.component<TextArea>()
		.member(&TextArea::text, "text")
		.member(&TextArea::placeholder, "placeholder")
		.member(&TextArea::max_length, "max_length")
		.member(&TextArea::font_size, "font_size")
		.member(&TextArea::line_spacing, "line_spacing")
		.member(&TextArea::bg_color, "bg_color")
		.member(&TextArea::border_color, "border_color")
		.member(&TextArea::focus_border_color, "focus_border_color")
		.member(&TextArea::text_color, "text_color")
		.member(&TextArea::placeholder_color, "placeholder_color")
		.member(&TextArea::caret_color, "caret_color")
		.member(&TextArea::roundness, "roundness")
		.member(&TextArea::hovered, "hovered")
		.member(&TextArea::caret_blink, "caret_blink");
	world.component<Dropdown>()
		.member(&Dropdown::selected, "selected")
		.member(&Dropdown::placeholder, "placeholder")
		.member(&Dropdown::open, "open")
		.member(&Dropdown::font_size, "font_size")
		.member(&Dropdown::row_height, "row_height")
		.member(&Dropdown::bg_color, "bg_color")
		.member(&Dropdown::border_color, "border_color")
		.member(&Dropdown::text_color, "text_color")
		.member(&Dropdown::panel_color, "panel_color")
		.member(&Dropdown::hover_color, "hover_color")
		.member(&Dropdown::roundness, "roundness")
		.member(&Dropdown::hovered, "hovered")
		.member(&Dropdown::hover_index, "hover_index");

	world.component<UIClickRequest>();
	world.component<OnClick>();

	// Scripting — expose the components to scripts so they can read/write UI state (e.g.
	// self.GetProgressBar().value = x). Components are registered as reference types and only their
	// meta-reflected members are exposed; unreflected members (std::function callbacks, Dropdown's
	// options vector, Stack's enum direction, Label's align) are skipped automatically. The draw-list
	// types and OnClick are intentionally left engine-only.
	scripting::RegisterValueTypeForScripts(world, world.component<core::Rect>());
	scripting::RegisterValueTypeForScripts(world, world.component<NineSlice>()); // a member of Panel and Button
	scripting::RegisterComponentForScripts(world, world.component<UIRect>());
	scripting::RegisterComponentForScripts(world, world.component<UIElement>());
	scripting::RegisterComponentForScripts(world, world.component<Panel>());
	scripting::RegisterComponentForScripts(world, world.component<Image>());
	// Scripts bind Image.fit and Button.icon_placement as ints; FitMode_* and IconPlacement_* name their values.
	{
		std::vector<scripting::ScriptConstant> fit_constants;
		for (const auto& entry : kFitModeNames) {
			fit_constants.push_back(
				{.name = "FitMode_" + std::string{entry.name},
				 .type = scripting::ScriptValueType::MakeInt(),
				 .value_str = std::to_string(static_cast<int>(entry.mode))}
			);
		}
		for (const auto& entry : kFillModeNames) {
			fit_constants.push_back(
				{.name = "FillMode_" + std::string{entry.name},
				 .type = scripting::ScriptValueType::MakeInt(),
				 .value_str = std::to_string(static_cast<int>(entry.mode))}
			);
		}
		for (const auto& entry : kIconPlacementNames) {
			fit_constants.push_back(
				{.name = "IconPlacement_" + std::string{entry.name},
				 .type = scripting::ScriptValueType::MakeInt(),
				 .value_str = std::to_string(static_cast<int>(entry.placement))}
			);
		}
		scripting::RegisterGlobalConstantsForScripts(world, fit_constants);
	}
	scripting::RegisterComponentForScripts(world, world.component<Label>());
	scripting::RegisterComponentForScripts(world, world.component<Button>());
	scripting::RegisterComponentForScripts(world, world.component<Slider>());
	scripting::RegisterComponentForScripts(world, world.component<ProgressBar>());
	scripting::RegisterComponentForScripts(world, world.component<Spinner>());
	scripting::RegisterComponentForScripts(world, world.component<Stack>());
	scripting::RegisterComponentForScripts(world, world.component<UIAnchor>());
	scripting::RegisterComponentForScripts(world, world.component<ScrollRect>());
	scripting::RegisterComponentForScripts(world, world.component<Modal>());
	scripting::RegisterComponentForScripts(world, world.component<Checkbox>());
	scripting::RegisterComponentForScripts(world, world.component<Radio>());
	scripting::RegisterComponentForScripts(world, world.component<TextInput>());
	scripting::RegisterComponentForScripts(world, world.component<TextArea>());
	scripting::RegisterComponentForScripts(world, world.component<Dropdown>());

	// SetOnClick(button, @OnClicked) — bind a script function as a button's click handler. The
	// callback is entity-first (script functions have no implicit receiver): `void OnClicked(Entity
	// button)`. The handle is wrapped into the button's existing OnClick std::function component —
	// the same storage C++ callers use — so DispatchClick and UIClickRequest fire it unchanged.
	scripting::RegisterCallbackFunctionForScripts(
		world,
		{
			.name = "SetOnClick",
			.fixed_params =
				{{.type = scripting::ScriptValueType::MakeObject(world.component<scripting::ScriptEntityRef>()),
				  .by_reference = false,
				  .name = "button"}},
			.callback =
				{
					.funcdef_name = "ClickCallback",
					.params =
						{{.type = scripting::ScriptValueType::MakeObject(world.component<scripting::ScriptEntityRef>()),
						  .by_reference = false,
						  .name = "button"}},
					.name = "onClick",
				},
		},
		[](const scripting::IScriptCallContext& ctx, flecs::world&, scripting::IScriptFunctionHandle* handle) {
			const auto* ref = static_cast<scripting::ScriptEntityRef*>(ctx.GetArgObject(0));
			if (!ref) return;
			const flecs::entity button = ref->GetEntity();
			if (!handle) {
				button.remove<OnClick>(); // SetOnClick(button, null) clears the handler
				return;
			}
			handle->AddRef();
			const auto handle_sp =
				std::shared_ptr<scripting::IScriptFunctionHandle>(handle, [](scripting::IScriptFunctionHandle* h) {
					if (h) h->Release();
				});
			button.set<OnClick>({[handle_sp](const flecs::entity clicked) {
				scripting::ScriptEntityRef clicked_ref{clicked};
				const void* args[] = {&clicked_ref};
				handle_sp->Invoke(clicked.world(), args, 1);
			}});
		}
	);

	// (3) Systems — split across phases (PreUpdate layout, OnUpdate interaction, PreStore build, OnUIFlush render).
	RegisterUISystems(world);
	RegisterUIBindings(world);
	RegisterUILevelLoaders(world);
	RegisterUIScriptFactories(world);

	ecs::Log(world).info("[UIModule] Registered UI components, draw list, and systems with Flecs");
}

} // namespace engine::ui
