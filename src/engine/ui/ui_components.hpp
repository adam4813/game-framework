#pragma once

#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

#include "engine/assets/assets.hpp"
#include "engine/core/core.hpp"

// Data-driven 2D UI. An entity becomes a UI element by pairing a UIRect (its position + size)
// with one or more visual components (Panel, Label, Button). Behaviour is attached as extra
// components on the same entity (OnClick handler from ui_events.hpp, audio::SoundEffect, ...), so
// a "button" is simply the composition UIRect + Button + OnClick + SoundEffect — no bespoke widget
// classes.
//
// Rendering is deferred (see engine/draw2d/draw_list.hpp): the visual systems draw nothing
// themselves. They append draw commands to the draw2d::DrawList singleton, then a single flush system
// moves them into the RenderFrame in order. Draw order is FIFO, refined by the entity hierarchy (a
// child composites on top of its parent) and an optional UIElement.z_index layer.
//
// This header holds only plain-data components (and pure-data singletons/tags). The deferred-render
// types live in engine/draw2d, callback/behaviour components in ui_events.hpp, the Create*
// factories in ui_factories.hpp, and the systems in ui_systems.hpp.
namespace engine::ui {

// Position + size of a UI element in screen-space pixels. Every UI entity carries exactly one.
// Wraps core::Rect so hit-testing and the 2D draw calls share the same primitive.
struct UIRect {
	core::Rect rect{};

	[[nodiscard]] bool Contains(const glm::vec2 point) const { return rect.Contains(point); }
};

// Optional per-element metadata. Absent means visible with z_index 0. Higher z_index draws on
// top of lower ones regardless of hierarchy/FIFO position.
struct UIElement {
	int z_index{0};
	bool visible{true};
};

// Nine-slice insets for a textured Panel or Button background, in texels measured inward from each edge of the
// texture. The four corners keep their native size, the four edges and the center stretch to fill the rest of
// the element (or repeat 1:1 when `tile` is set). All insets zero (the default) means no nine-slice: the texture
// tiles at 1:1 as before. A target smaller than the insets shrinks the corners proportionally.
struct NineSlice {
	float left{0.0F};
	float top{0.0F};
	float right{0.0F};
	float bottom{0.0F};
	bool tile{false}; // edges and center repeat instead of stretching

	[[nodiscard]] bool Active() const { return left > 0.0F || top > 0.0F || right > 0.0F || bottom > 0.0F; }
};

// Asset Roles for UI textures (ADR 0012): exclusive relationships from a UI element to an image Asset, registered
// with assets::RegisterAssetRole, so each pair counts as one user of its texture. The texture's size is its
// assets::ImageData, known headless. Level JSON names each by path, as the "texture" field of its component.
//
//   assets::UsePath<ui::ImageTexture>(icon, "textures/x.png");
//   panel.add<ui::PanelTexture>(assets::CreateImage(world, w, h, rgba)); // a runtime image its maker destroys

// A Panel's background, in place of its solid fill.
struct PanelTexture {
	static constexpr auto kLoad = &assets::LoadTexture;
};
// What an Image draws.
struct ImageTexture {
	static constexpr auto kLoad = &assets::LoadTexture;
};
// A Button's background, in place of its solid fill.
struct ButtonTexture {
	static constexpr auto kLoad = &assets::LoadTexture;
};
// The icon a Button draws, placed by Button::icon and icon_placement.
struct ButtonIcon {
	static constexpr auto kLoad = &assets::LoadTexture;
};

// Filled background box with an optional border. Used on its own for containers/backdrops or
// combined with a Label to make a titled panel. Its texture, if any, is the (PanelTexture, image) pair: tinted by
// `color`, it replaces the solid fill.
struct Panel {
	core::Rgba color{core::colors::Panel};
	core::Rgba border_color{core::colors::Border};
	float border_thickness{2.0F};
	float roundness{0.0F};  // 0 = square corners; >0 = rounded (fraction of the shorter side)
	NineSlice nine_slice{}; // optional insets: draw the PanelTexture as a nine-slice instead of tiling it
};

// How an Image's source region maps into its UIRect.
//   Stretch: fill the rect, distorting the aspect ratio.
//   Fit:     scale uniformly to fit inside the rect (letterbox: the rect's spare space stays empty).
//   Fill:    scale uniformly to cover the rect, cropping the source's overflow.
//   Tile:    repeat the source at 1:1 texel-to-pixel (what a Panel's and a Button's background texture do).
// Keeps the default `int` underlying type: reflected enums are serialized as 4 bytes.
enum class FitMode { Stretch, Fit, Fill, Tile };

// The one name table for FitMode: `json` is the level-JSON spelling, `name` the reflected constant and script
// constant suffix (FitMode_<name>). Add a new FitMode here too.
struct FitModeName {
	std::string_view json;
	std::string_view name;
	FitMode mode;
};
inline constexpr std::array<FitModeName, 4> kFitModeNames{{
	{.json = "stretch", .name = "Stretch", .mode = FitMode::Stretch},
	{.json = "fit", .name = "Fit", .mode = FitMode::Fit},
	{.json = "fill", .name = "Fill", .mode = FitMode::Fill},
	{.json = "tile", .name = "Tile", .mode = FitMode::Tile},
}};

// Which way an Image's fill overlay runs. The fill grows from the bottom (Vertical), the left (Horizontal) or
// clockwise from the top (Radial, a cooldown wheel), and the overlay covers the unfilled remainder. Keeps the default `int` underlying type: reflected enums are serialized as 4
// bytes.
enum class FillMode { Vertical, Horizontal, Radial };

// The one name table for FillMode: `json` is the level-JSON spelling, `name` the reflected constant and script
// constant suffix (FillMode_<name>). Add a new FillMode here too.
struct FillModeName {
	std::string_view json;
	std::string_view name;
	FillMode mode;
};
inline constexpr std::array<FillModeName, 3> kFillModeNames{{
	{.json = "vertical", .name = "Vertical", .mode = FillMode::Vertical},
	{.json = "horizontal", .name = "Horizontal", .mode = FillMode::Horizontal},
	{.json = "radial", .name = "Radial", .mode = FillMode::Radial},
}};

// A texture drawn into the element's UIRect: an icon, a crosshair, a portrait. The texture is the entity's
// (ImageTexture, image) pair; an Image with none, or one whose file failed to load, draws nothing. `source` selects a
// sub-rectangle of the texture in texels (an atlas cell); a zero width or height means the whole
// texture. `tint` multiplies the texels (white leaves them unchanged). Combine with a Panel on the same entity for a
// backdrop.
// `fill` (0..1, clamped) is the visible portion for a cooldown or progress mask: `overlay_color` is drawn over the
// unfilled remainder, growing from the bottom (Vertical), left (Horizontal) or clockwise from the top (Radial). The default 1 draws no overlay. Bind
// `fill` to a data point (blackboard key or reflected field such as timer::Cooldown.progress) like a ProgressBar.
struct Image {
	FitMode fit{FitMode::Stretch};
	core::Rect source{};
	core::Rgba tint{.r = 255, .g = 255, .b = 255, .a = 255};
	float fill{1.0F};
	FillMode fill_mode{FillMode::Vertical};
	core::Rgba overlay_color{.r = 0, .g = 0, .b = 0, .a = 160};
};

// Horizontal text placement of a Label within its UIRect.
enum class TextAlign { Left, Center, Right };

// Static text drawn (vertically centred) within the element's UIRect. When `wrap` is set the text is
// word-wrapped to the UIRect width and laid out top-aligned across multiple lines. An `outline` above zero
// rings the text with `outline_color`, that many pixels wide, so it reads over a busy background.
struct Label {
	std::string text;
	float font_size{20.0F};
	core::Rgba color{core::colors::Text};
	TextAlign align{TextAlign::Center};
	bool wrap{false};         // word-wrap to the UIRect width (multi-line, top-aligned)
	float line_spacing{4.0F}; // extra pixels between wrapped lines
	float outline{0.0F};
	core::Rgba outline_color{.r = 0, .g = 0, .b = 0, .a = 255};
};

// Where a Button's icon sits relative to its label.
//   Beside:   the icon is left of the label, the pair centered together (just the icon when the label is empty).
//   IconOnly: the icon fills the button's inner area and the label is not drawn.
// Keeps the default `int` underlying type: reflected enums are serialized as 4 bytes.
enum class IconPlacement { Beside, IconOnly };

// The one name table for IconPlacement: `json` is the level-JSON spelling, `name` the reflected constant and
// script constant suffix (IconPlacement_<name>). Add a new IconPlacement here too.
struct IconPlacementName {
	std::string_view json;
	std::string_view name;
	IconPlacement placement;
};
inline constexpr std::array<IconPlacementName, 2> kIconPlacementNames{{
	{.json = "beside", .name = "Beside", .placement = IconPlacement::Beside},
	{.json = "icon_only", .name = "IconOnly", .placement = IconPlacement::IconOnly},
}};

// Clickable button. The stylable fields describe its look; the trailing fields are runtime state
// written each frame by UIButtonInteraction (never set them by hand). When a click completes the
// interaction system invokes the entity's OnClick handler and fires its audio::SoundEffect, if
// present. A (ButtonTexture, image) pair replaces the solid fill with a texture tinted by hover and press.
struct Button {
	std::string label;
	float font_size{22.0F};
	core::Rgba normal{core::colors::Accent};
	core::Rgba hover{core::colors::PanelHi};
	core::Rgba pressed_color{core::colors::Panel};
	core::Rgba border_color{core::colors::Border};
	core::Rgba text_color{core::colors::Text};
	float roundness{0.25F};
	float border_thickness{2.0F};
	NineSlice nine_slice{}; // optional insets: draw the ButtonTexture as a nine-slice instead of tiling it
	// The icon's fit, source rect and tint, drawn by the same path as Image. The icon itself is the (ButtonIcon, image)
	// pair: with none the button draws no icon.
	Image icon{};
	IconPlacement icon_placement{IconPlacement::Beside};

	// === Runtime interaction state (written by UIButtonInteraction) ===
	bool hovered{false}; // cursor is over the button this frame
	bool pressed{false}; // press started on the button and the mouse is still held
	bool clicked{false}; // true only on the frame a click completes (press + release while hovered)
};

// Global UI configuration singleton. Set once at game startup via ui::SetDefaultClickSound or by
// setting this singleton directly. It is the theme the Create* factories build from: CreateButton
// auto-attaches the click sound and copies `button`'s style (its label, icon and runtime state are
// ignored), CreateModal takes `modal_panel` and `modal_backdrop`, and CreateLabel takes `label_color`.
// Changing it restyles widgets created afterwards, not existing ones.
struct UIConfig {
	std::string default_click_sound_path; // empty = no default sound
	Button button{};
	Panel modal_panel{.color = core::colors::Panel, .roundness = 0.1F};
	core::Rgba modal_backdrop{.r = 6, .g = 8, .b = 6, .a = 200};
	core::Rgba label_color{core::colors::Text};
};

// Cached per-frame UI input state singleton, recomputed at the very start of the interaction phase
// by UIUpdateModalState. `any_open` lets button/widget hit-tests cheaply honour modal input-blocking
// without querying all modals. `pointer_consumed` is a short-term "stop propagation" flag: a widget
// on top (a dismissing modal backdrop, an open dropdown's list) sets it when it handles the press,
// and every widget's interactability check skips once it is set — so the click isn't also delivered
// to whatever sits beneath. (A full per-event capture/bubble model would supersede this.)
struct UIModalState {
	bool any_open{false};
	bool pointer_consumed{false};
};

// Keyboard-focus singleton: the UI entity currently receiving typed text (a focused text field), or
// an invalid entity when nothing is focused. Text-input systems apply InputState.text_input and the
// editing keys only to the focused element; clicking a field moves focus, clicking elsewhere clears
// it. Holds an entity handle — validate with `focused.is_alive()` before use, since the focused
// element may be destroyed on scene teardown.
struct UIFocus {
	flecs::entity focused;
};

// Singleton: the pointer the widgets act on this Frame, before UICapture withholds it from gameplay. The button and the
// scroll are the "ui_click" and "ui_scroll" Actions, so a game can rebind them.
struct UIPointer {
	glm::vec2 position{0.0F}; // Canvas pixels
	bool down{false};
	bool pressed{false};    // went down this Frame
	glm::vec2 scroll{0.0F}; // notches this Frame, up is +y
};

// Programmatic click request. Add this tag to a Button entity (from a script, a test, or the
// flecs-api tool) to fire its OnClick handler + SoundEffect exactly as a real mouse click would,
// without synthesising mouse input. UIButtonClickRequest consumes and removes it each frame.
struct UIClickRequest {};

// Horizontal interactive slider. Drag the thumb (or click anywhere on the track) to set
// `value`. The `on_change` callback fires whenever the value changes via interaction.
// Set `step > 0` to snap to discrete increments (e.g. step=1 for integer sliders).
struct Slider {
	float value{0.5F};
	float min{0.0F};
	float max{1.0F};
	float step{0.0F}; // 0 = continuous; > 0 = snap to nearest multiple of step from min

	core::Rgba track_color{core::colors::PanelHi};
	core::Rgba fill_color{core::colors::Accent};
	core::Rgba thumb_color{core::colors::Text};
	core::Rgba thumb_hover_color{core::colors::Title};
	float thumb_radius{8.0F};
	float track_height{6.0F};

	// === Runtime state (written by UISliderInteraction) ===
	bool hovered{false};
	bool dragging{false};

	// Called with the slider and its new `value` when it changes via interaction. Reach the world through
	// `widget.world()`, as every widget callback does: a captured world is read-only while systems run.
	std::function<void(flecs::entity, float)> on_change;

	// Normalised position in [0, 1].
	[[nodiscard]] float Fraction() const {
		const float range = max - min;
		if (range <= 0.0F) {
			return 0.0F;
		}
		return glm::clamp((value - min) / range, 0.0F, 1.0F);
	}
};

// Determinate value/progress bar. Non-interactive: game or script code drives `value`.
struct ProgressBar {
	float value{0.0F};
	float min{0.0F};
	float max{1.0F};
	core::Rgba fill_color{core::colors::Accent};
	core::Rgba track_color{core::colors::PanelBg};
	core::Rgba border_color{core::colors::Border};
	float border_thickness{2.0F};
	float roundness{0.35F};

	// Normalised fill in [0, 1].
	[[nodiscard]] float Fraction() const {
		const float range = max - min;
		if (range <= 0.0F) {
			return 0.0F;
		}
		return glm::clamp((value - min) / range, 0.0F, 1.0F);
	}
};

// Indeterminate loading spinner: `dots` dots rotating around the element's centre, trailing in
// opacity. `phase` is advanced every frame by UISpinnerAnimate.
struct Spinner {
	core::Rgba color{core::colors::Accent};
	float radius{18.0F};    // radius of the ring the dots travel on
	float dot_radius{4.0F}; // radius of each dot
	int dots{8};
	float speed{6.0F}; // angular speed in radians/second
	float phase{0.0F}; // current rotation, advanced by the animate system
};

// Layout direction for a Stack.
enum class StackDirection { Vertical, Horizontal };

// Auto-layout container: positions its direct UI children one after another along `direction`,
// starting at its own UIRect origin (+ padding), each separated by `spacing`. UIStackLayout writes
// the children's UIRect positions every frame; when `stretch` is set it also stretches them on the
// cross axis to fill the stack's width/height. The stack keeps each child's main-axis size.
struct Stack {
	StackDirection direction{StackDirection::Vertical};
	float spacing{8.0F};
	float padding{0.0F};
	bool stretch{true};
};

// Anchored placement. UILayout (before any Stack layout) positions the element's UIRect against a reference
// rect: the parent's UIRect when it has one, otherwise the canvas (the fixed logical size, so a window resize
// never moves it). The element's size is untouched.
//   x = ref.x + anchor.x * ref.w + sign(anchor.x) * offset.x - pivot.x * rect.w   (same for y)
// where sign(a) = -1 when a > 0.5 and +1 otherwise (so exactly 0.5 moves right/down). This is the "inward" form of
// the plain `+ offset.x`: for anchor <= 0.5 it is identical, for anchor > 0.5 the offset is mirrored.
// `anchor` and `pivot` are fractions of the reference rect and of the element. A negative `pivot` component
// (default -1) means "same as the anchor" on that axis. `offset` is in pixels and moves the element inward
// from the anchored edge: sign(a) is -1 when a > 0.5 (right or bottom half) and +1 otherwise, so a
// bottom-right label with offset {12, 12} sits 12 px in from both edges. A Stack child ignores its UIAnchor
// (the Stack owns its position); an anchored Stack is placed first, then lays out its children.
struct UIAnchor {
	glm::vec2 anchor{0.0F};
	glm::vec2 pivot{-1.0F};
	glm::vec2 offset{0.0F};
};

// Scrollable viewport. Clips its children to its own UIRect and offsets them by `-scroll`, so a
// (usually Stack-laid-out) child tree taller/wider than the viewport can be scrolled through. The
// mouse wheel scrolls while hovering; `content_size` is recomputed from the children each frame by
// UIScrollRectUpdate, which also clamps `scroll` and draws the scrollbar/thumb. The thumb can be
// clicked and dragged to scroll.
struct ScrollRect {
	glm::vec2 scroll{0.0F};
	glm::vec2 content_size{0.0F}; // auto-computed (unscrolled bounds of children)
	bool vertical{true};
	bool horizontal{false};
	float scrollbar_thickness{10.0F};
	float wheel_speed{28.0F};
	core::Rgba track_color{core::colors::PanelBg};
	core::Rgba thumb_color{core::colors::PanelHi};

	// === Runtime drag state (written by UIScrollRectUpdate) ===
	bool dragging_v{false};        // currently dragging the vertical thumb
	bool dragging_h{false};        // currently dragging the horizontal thumb
	float drag_start_mouse{0.0F};  // mouse axis position when drag began
	float drag_start_scroll{0.0F}; // scroll value when drag began
};

// Dialog overlay. When `open`, the element and its subtree render above everything else (use a
// high UIElement.z_index, set by CreateModal) behind a full-screen dimming backdrop, and — while
// any modal is open — only elements inside an open modal receive clicks. Closed modals skip both
// drawing and interaction for their whole subtree.
struct Modal {
	bool open{true};
	core::Rgba backdrop_color{.r = 6, .g = 8, .b = 6, .a = 200};
	bool close_on_backdrop{false};
};

// Toggleable boolean control: a small box that shows a check mark when `checked`, with an optional
// `label` drawn to its right. UICheckboxInteraction toggles `checked` on click and fires `on_change`
// with the new state. Radio is the grouped, mutually-exclusive variant.
struct Checkbox {
	bool checked{false};
	std::string label;
	float font_size{18.0F};
	float box_size{22.0F};
	core::Rgba box_color{core::colors::PanelHi};
	core::Rgba check_color{core::colors::Accent};
	core::Rgba border_color{core::colors::Border};
	core::Rgba text_color{core::colors::Text};
	float roundness{0.2F};

	// === Runtime state (written by UICheckboxInteraction) ===
	bool hovered{false};

	// Called with the checkbox and its new checked state when toggled via interaction.
	std::function<void(flecs::entity, bool)> on_change;
};

// Grouped, mutually-exclusive toggle (a "radio button"): all Radios sharing the same non-empty
// `group` string form one set — selecting one (`selected = true`) deselects the others.
// UIRadioInteraction renders a circle with a filled dot when selected and an optional `label`. When
// clicked it selects this option, clears the rest of the group, and fires `on_change` with `value`.
struct Radio {
	std::string group; // radios with the same group are mutually exclusive
	std::string value; // identifies this option (passed to on_change)
	bool selected{false};
	std::string label;
	float font_size{18.0F};
	float radius{11.0F};
	core::Rgba circle_color{core::colors::PanelHi};
	core::Rgba dot_color{core::colors::Accent};
	core::Rgba border_color{core::colors::Border};
	core::Rgba text_color{core::colors::Text};

	// === Runtime state (written by UIRadioInteraction) ===
	bool hovered{false};

	// Called with the radio and its `value` when it becomes selected via interaction.
	std::function<void(flecs::entity, const std::string&)> on_change;
};

// Single-line editable text field. Click to focus (tracked by the UIFocus singleton); while focused
// it consumes InputState.text_input (appending to `text`) and Backspace (held-to-repeat), and Enter
// fires `on_submit`. `on_change` fires whenever the text changes. Shows dimmed `placeholder` when
// empty, and a blinking caret while focused. The displayed text is clipped to the field.
struct TextInput {
	std::string text;
	std::string placeholder;
	int max_length{0}; // 0 = unlimited
	float font_size{18.0F};
	core::Rgba bg_color{core::colors::PanelBg};
	core::Rgba border_color{core::colors::Border};
	core::Rgba focus_border_color{core::colors::Accent};
	core::Rgba text_color{core::colors::Text};
	core::Rgba placeholder_color{core::colors::Subtle};
	core::Rgba caret_color{core::colors::Text};
	float roundness{0.15F};

	// === Runtime state (written by the text-input systems) ===
	bool hovered{false};
	float caret_blink{0.0F}; // advances while focused; drives the caret blink

	// Called with the widget and its current text whenever it changes via editing.
	std::function<void(flecs::entity, const std::string&)> on_change;
	// Called with the widget and its current text when Enter is pressed while focused.
	std::function<void(flecs::entity, const std::string&)> on_submit;
};

// Multi-line editable text field. Behaves like TextInput, but Enter inserts a newline (the text is
// word-wrapped to the field width) rather than submitting. Click to focus; consumes typed text and
// Backspace while focused; shows a blinking caret.
struct TextArea {
	std::string text;
	std::string placeholder;
	int max_length{0}; // 0 = unlimited
	float font_size{18.0F};
	float line_spacing{4.0F};
	core::Rgba bg_color{core::colors::PanelBg};
	core::Rgba border_color{core::colors::Border};
	core::Rgba focus_border_color{core::colors::Accent};
	core::Rgba text_color{core::colors::Text};
	core::Rgba placeholder_color{core::colors::Subtle};
	core::Rgba caret_color{core::colors::Text};
	float roundness{0.08F};

	// === Runtime state (written by the text-input systems) ===
	bool hovered{false};
	float caret_blink{0.0F};

	// Called with the widget and its current text whenever it changes via editing.
	std::function<void(flecs::entity, const std::string&)> on_change;
};

// Drop-down selector: a closed box showing the selected option (or `placeholder`); clicking toggles
// `open`, revealing the option list below. UIDropdownInteraction sets `selected` (an index into
// `options`) on choosing an option, closes the list, and fires `on_change`. The open list renders
// above sibling UI and closes on selection or an outside click.
struct Dropdown {
	std::vector<std::string> options;
	int selected{-1}; // index into options; -1 = none selected
	std::string placeholder{"Select..."};
	bool open{false};
	float font_size{18.0F};
	float row_height{28.0F};
	core::Rgba bg_color{core::colors::PanelBg};
	core::Rgba border_color{core::colors::Border};
	core::Rgba text_color{core::colors::Text};
	core::Rgba panel_color{core::colors::Panel};
	core::Rgba hover_color{core::colors::PanelHi};
	float roundness{0.15F};

	// === Runtime state (written by UIDropdownInteraction) ===
	bool hovered{false};
	int hover_index{-1}; // option row under the cursor while open, or -1

	// Called with the dropdown and the newly selected index when an option is chosen.
	std::function<void(flecs::entity, int)> on_change;

	// Text shown in the closed box: the selected option, or the placeholder when nothing is selected.
	[[nodiscard]] const std::string& DisplayText() const {
		if (selected >= 0 && static_cast<size_t>(selected) < options.size()) {
			return options[static_cast<size_t>(selected)];
		}
		return placeholder;
	}
};

} // namespace engine::ui
