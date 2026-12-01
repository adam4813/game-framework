#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

#include "engine/core/core.hpp"
#include "engine/platform/debug_ui.hpp"

namespace engine::audio {
class SynthSource;
} // namespace engine::audio

// Platform abstraction. All Raylib/ImGui calls live behind this interface so game logic stays engine-agnostic.
// Implementations: RaylibBackend (platform/raylib/) and HeadlessPlatform (platform/headless_platform.hpp, no window:
// servers, tools, tests) — a new pure virtual here must be added to both.
namespace engine::platform {

class Platform;

struct PlatformRef {
	Platform* ptr;
};

// Projection mode for a 3D camera. Perspective applies a vertical field of view; Orthographic
// uses a fixed world-space view height (Camera3DParams::ortho_size) with no foreshortening.
enum class CameraProjection : uint8_t { Perspective, Orthographic };

// Parameters for a 3D camera. Uses glm math types (a core dependency) so game code gets the
// vector operations for free. Converted to the backend's native camera when BeginMode3D is called.
// `fov_y` is the vertical field of view for perspective cameras; `ortho_size` is the vertical view
// height in world units for orthographic cameras.
struct Camera3DParams {
	glm::vec3 position{0.0f};
	glm::vec3 target{0.0f};
	glm::vec3 up{0.0f, 1.0f, 0.0f};
	float fov_y = 60.0f;
	CameraProjection projection = CameraProjection::Perspective;
	float ortho_size = 20.0f;
};

// The depths a 3D pass draws between, for either projection. Every backend clips here, whatever the Camera component's
// own planes say (those only bound the engine's draw culling).
constexpr float kClipNear = 0.01f;
constexpr float kClipFar = 1000.0f;

struct ShaderStage {
	std::string type; // "vertex", "fragment", "geometry", "compute", etc.
	std::string path; // full resolved path to the shader source file
};

struct DrawMaterial {
	int texture{-1}; // albedo texture handle (-1 = no texture / solid colour)
	int shader{-1};  // shader handle (-1 = backend default for this draw path)
	core::Rgba tint{.r = 255, .g = 255, .b = 255, .a = 255};
	bool wireframe{false};
	bool cast_shadow{true};
	bool unlit{false};            // draw the tint as-is, skipping the scene lighting
	bool double_sided{false};     // no back-face culling; the lit shaders flip a back face's normal
	// When false, the draw tests depth but doesn't write it (the translucent pass, the occluder ghost). Honored by the
	// direct draw calls (DrawCube ... DrawSkinnedMesh, DrawDynamicMesh); SubmitBatch ignores it.
	bool depth_write{true};
	bool fade_transparent{false}; // selects the occluder-fade shader's transparent (ghost) pass
};

// Identifiers for the backend's built-in unit primitive meshes. Fetch a batchable handle for one
// via Platform::PrimitiveMesh; the handle is used as RenderCommand::mesh so the backend can group
// and GPU-instance many copies of the same primitive in a single draw call.
enum class PrimitiveShape : uint8_t {
	Cube,     // unit cube, centred at the origin
	Sphere,   // unit-radius sphere
	Plane,    // 1x1 quad on the local XZ plane, +Y normal
	Cylinder, // unit-radius, unit-height cylinder, base at y=0
};

// A single backend-agnostic draw request. The render queue fills a buffer of these each frame and
// hands them to the backend, which groups them by (mesh, shader, texture, flags) and issues one
// instanced draw per group. Set exactly one of `mesh` (a handle from PrimitiveMesh) and `model` (a handle from
// LoadMesh). A model command draws every sub-mesh of the model with its authored texture, color and double-sided
// flag, as DrawMesh does; the backend expands them, so there is one command per entity.
// `tint` in `material` is applied per-instance, so instances of the same mesh/shader/texture batch
// together regardless of colour.
struct RenderCommand {
	int mesh{-1};
	int model{-1};
	glm::mat4 transform{1.0f};
	DrawMaterial material{};
};

// A bounding sphere in a model's local space.
struct BoundingSphere {
	glm::vec3 center{0.0f};
	float radius = 0.0f;
};

// Aggregate counters returned by SubmitBatch so the engine can display render stats.
struct BatchStats {
	int draw_calls{0};
	int instances{0};     // commands drawn; a model counts once, however many sub-meshes it has
	double group_ms{0.0}; // time spent grouping/sorting commands into batches (CPU)
	double draw_ms{0.0};  // time spent issuing the instanced draws (CPU submit, incl. VBO upload)
};

// One point light as the lit shaders consume it. Attenuation is 1 / (constant + linear*d + quadratic*d^2), taken
// smoothly to zero at `range`. Point lights cast no shadows.
struct PointLightParams {
	uint64_t id = 0;          // the light's entity; breaks ties so the same lights are kept every frame
	glm::vec3 position{0.0f}; // world space
	core::Rgba color{.r = 255, .g = 255, .b = 255, .a = 255};
	float intensity = 1.0f;
	float constant = 1.0f;
	float linear = 0.09f;
	float quadratic = 0.032f;
	float range = 0.0f; // world units; a light with no range gives no light
};

// What SetLighting did with the frame's point lights.
struct LightingStats {
	int visible = 0;         // lights the frame evaluates
	int dropped = 0;         // lights in view but over the frame's budget
	int cluster_dropped = 0; // light entries over the per-cluster budget, summed over the clusters
	double cluster_ms = 0.0; // CPU time culling the lights and building the cluster lists
};

// Scene lighting pushed to the 3D lit shader before primitives are drawn. A single directional
// light plus ambient term drives Phong shading; planar projected shadows are cast onto a ground
// plane at `shadow_ground_y` (ideal for a flat playfield).
struct LightParams {
	glm::vec3 direction{-0.5f, -1.0f, -0.35f}; // direction the light travels (world space)
	core::Rgba light_color{.r = 255, .g = 244, .b = 214, .a = 255};
	float light_intensity = 1.0f;
	core::Rgba ambient_color{.r = 120, .g = 130, .b = 150, .a = 255};
	float ambient_intensity = 0.35f;
	float specular_strength = 0.4f;
	float shininess = 24.0f;

	bool shadows_enabled = true;
	float shadow_ground_y = 0.0f;
	core::Rgba shadow_color{.r = 10, .g = 12, .b = 16, .a = 120};
};

// A skeletal pose: which clip of an animation set, and how far into it, in seconds. A value struct (not a
// component) so blending can add fields later and change only the backend.
struct SkeletalPose {
	int clip = 0;
	float time = 0.0f;
};

// Occluder-fade configuration pushed to fade-aware shaders (e.g. the upright-quad cutout shader).
// Upright sprites that cover `focus` (typically the camera's LookAt target, i.e. the player) on
// screen become alpha-blended translucent so the focus shows through. The test is screen-space, so
// tall quads leaning over the focus fade too. `enabled == false` (or `strength == 0`) renders those
// shaders as a plain cutout.
struct OcclusionFadeParams {
	glm::vec3 focus{0.0f};  // world-space point to keep visible
	float radius = 130.0f;  // screen-space radius (pixels) of the fade region around the focus
	float strength = 0.75f; // transparency applied over the focus (0 = off, 1 = fully invisible)
	bool enabled = false;
};

enum class MouseButton { Left = 0, Right = 1 };

// How a windowed Platform paces Frames, set apart from the simulation's Tick rate (fixed_step::FixedStepConfig): the
// Frame rate is how often the game renders, never how fast it simulates.
enum class FrameRateMode {
	Capped,   // at most `cap` Frames per second
	VSync,    // one Frame per display refresh
	Uncapped, // as fast as the machine allows
};

struct FrameRate {
	FrameRateMode mode{FrameRateMode::Capped};
	// Frames per second; read only when mode is Capped.
	int cap{60};
};

class Platform {
public:
	using Rect = core::Rect;
	using Rgba = core::Rgba;
	virtual ~Platform() = default;

	// ── Lifecycle ──
	virtual void Init(int width, int height, std::string_view title) = 0;
	[[nodiscard]] virtual bool ShouldClose() const = 0;
	virtual void Shutdown() = 0;
	// True when this Platform draws to a window. A headless Platform (a server world, the tests) returns false, so
	// code that sets up rendering-only state can skip it.
	[[nodiscard]] virtual bool HasWindow() const = 0;
	// The logical canvas size the game draws on, fixed at Init. The window can be resized, maximized or made
	// fullscreen; the backend scales the canvas to fit it (letterboxed) and maps the mouse back to canvas pixels.
	[[nodiscard]] virtual int Width() const = 0;
	[[nodiscard]] virtual int Height() const = 0;
	// Fullscreen on or off. Desktop uses a borderless window over the whole monitor.
	virtual void SetFullscreen(bool fullscreen) = 0;
	[[nodiscard]] virtual bool IsFullscreen() const = 0;
	[[nodiscard]] virtual float DeltaTime() const = 0;
	[[nodiscard]] virtual double Time() const = 0;
	[[nodiscard]] virtual std::string AssetDirectory() const = 0;
	// Frames-per-second over a recent window, for render-stat overlays.
	[[nodiscard]] virtual int Fps() const = 0;
	// Sets how Frames are paced. Init starts at FrameRate{} (capped at 60). In a browser the page's animation frame
	// always paces Frames, so VSync and Uncapped are the same there and a cap can only lower the rate.
	virtual void SetFrameRate(const FrameRate& rate) = 0;

	// ── Frame ──
	virtual void BeginFrame(Rgba clear) = 0;
	virtual void EndFrame() = 0;

	// ── Input ──
	[[nodiscard]] virtual glm::vec2 MousePosition() const = 0;
	[[nodiscard]] virtual glm::vec2 MouseDelta() const = 0;
	// The same motion before canvas scaling: window pixels, so it is the same for a given hand movement at any window
	// size. Use it for look input. 0 where there is no pointer (headless).
	[[nodiscard]] virtual glm::vec2 MouseDeltaRaw() const = 0;
	[[nodiscard]] virtual glm::vec2 MouseWheel() const = 0;
	// Captures the cursor for mouselook: hidden, with unbounded relative motion in MouseDelta(). Opt-in:
	// nothing locks it by default. On the web the browser can drop the lock itself (Esc), so ask
	// IsCursorLocked() rather than assuming the last request held.
	virtual void SetCursorLocked(bool locked) = 0;
	[[nodiscard]] virtual bool IsCursorLocked() const = 0;
	[[nodiscard]] virtual bool MousePressed(MouseButton button) const = 0;
	[[nodiscard]] virtual bool MouseReleased(MouseButton button) const = 0;
	[[nodiscard]] virtual bool MouseDown(MouseButton button) const = 0;
	[[nodiscard]] virtual bool IsKeyDown(int key_code) const = 0;
	[[nodiscard]] virtual bool IsKeyPressedRepeat(int key_code) const = 0;
	[[nodiscard]] virtual bool IsMouseButtonDown(int button) const = 0;
	// Returns the next character typed this frame (Unicode codepoint), or 0 if none.
	// Useful for text input boxes. Returns one character per frame even if user holds a key.
	[[nodiscard]] virtual int CharInput() const = 0;
	// Returns text typed this frame (may contain multiple characters from repeat/IME).
	// Clears after the frame is read. Used by UI text input fields.
	[[nodiscard]] virtual std::string TextInput() const = 0;

	// ── Debug UI ──
	// The immediate-mode debug overlay. Always valid: a no-op DebugUi when compiled out.
	[[nodiscard]] virtual DebugUi& GetDebugUi() = 0;
	// Renders this frame's debug UI on top of everything drawn so far. Called once per frame by the
	// engine from the ecs::OnDebugUI phase; no-op while hidden or compiled out.
	virtual void DrawDebugUi() = 0;

	// ── 2D drawing ──
	virtual void DrawRect(Rect r, Rgba c) = 0;
	virtual void DrawRectLines(Rect r, float thickness, Rgba c) = 0;
	virtual void DrawRoundedRect(Rect r, float roundness, Rgba c) = 0;
	virtual void DrawRoundedRectLines(Rect r, float roundness, float thickness, Rgba c) = 0;
	virtual void DrawText(std::string_view text, float x, float y, float size, Rgba c) = 0;
	[[nodiscard]] virtual float MeasureText(std::string_view text, float size) const = 0;
	// Loads a TTF/OTF font file and makes it the font DrawText and MeasureText use from now on (the 2D UI
	// and game overlays; not the debug UI). Text is UTF-8; the printable ASCII and Latin-1 glyphs are loaded. Returns false and keeps the current font when the file can't
	// be loaded. Call after Init.
	virtual bool SetTextFont(std::string_view path) = 0;
	virtual void DrawLine(glm::vec2 a, glm::vec2 b, float thickness, Rgba c) = 0;
	virtual void DrawCircle(glm::vec2 center, float radius, Rgba c) = 0;
	// Draws the `src` region of `texture` (in texels) into `dest` (screen-space pixels), modulated by
	// `tint` (use white for the texture's own colours). A `src` the size of `dest` draws at native
	// resolution, 1:1 texel to pixel, repeating past the texture's edge via its wrap mode: low-res art
	// stays crisp, an N64-style look rather than a stretched blur. A different size scales it (nearest
	// or linear per SetTextureFilter). Falls back to a solid `tint` rect when the handle is invalid.
	// Handles come from LoadTexture. Used by the 2D UI layer; fit modes are resolved into `src` and
	// `dest` before this call.
	virtual void DrawTexturedRect(int texture, Rect src, Rect dest, Rgba tint) = 0;
	// Size of a loaded texture in texels, or (0, 0) for an invalid handle (and always on a headless platform).
	[[nodiscard]] virtual glm::vec2 TextureSize(int handle) const = 0;
	// Restricts subsequent 2D drawing to the rectangle `r` (screen-space pixels) until EndScissor
	// is called. Used by the UI layer to clip scrollable content. Calls are not nestable at the
	// backend level — the UI render pass intersects rectangles and issues a single active region.
	virtual void BeginScissor(Rect r) = 0;
	virtual void EndScissor() = 0;

	// ── 3D drawing ──
	// All 3D draw calls must occur between BeginMode3D and EndMode3D.
	virtual void BeginMode3D(const Camera3DParams& camera) = 0;
	virtual void EndMode3D() = 0;
	// Uploads scene lighting + shadow configuration to the lit shaders. Call once per frame after
	// BeginMode3D and before drawing primitives. Takes any number of point lights: those outside the camera's view are
	// culled, and the rest are kept within a budget (light_clusters.hpp).
	virtual LightingStats SetLighting(const LightParams& lighting, std::span<const PointLightParams> point_lights) = 0;
	// Uploads occluder-fade configuration to fade-aware shaders (upright cutout quads). Call once
	// per frame after BeginMode3D and before drawing the quads. A disabled value clears the effect.
	virtual void SetOcclusionFade(const OcclusionFadeParams& fade) = 0;
	virtual void DrawCube(const glm::mat4& transform, glm::vec3 size, const DrawMaterial& material) = 0;
	virtual void DrawSphere(const glm::mat4& transform, float radius, const DrawMaterial& material) = 0;
	virtual void DrawQuad(const glm::mat4& transform, glm::vec2 size, const DrawMaterial& material) = 0;
	virtual void DrawCapsule(const glm::mat4& transform, float radius, float height, const DrawMaterial& material) = 0;
	virtual void DrawMesh(int handle, const glm::mat4& transform, const DrawMaterial& material) = 0;
	// Draws a one-pixel line between two world-space points, unlit and depth-tested against the scene, so geometry
	// in front of it hides it. No thickness: desktop GL core profiles and WebGL only guarantee 1-pixel lines.
	virtual void DrawLine3D(glm::vec3 from, glm::vec3 to, Rgba color) = 0;

	// ── Batched instanced drawing ──
	// Returns a batchable mesh handle for a built-in unit primitive. Stable for the process
	// lifetime; use as RenderCommand::mesh.
	[[nodiscard]] virtual int PrimitiveMesh(PrimitiveShape shape) const = 0;
	// Draws a batch of commands, grouping by (mesh, shader, texture, flags) and GPU-instancing each
	// group in a single draw call. Must be called inside a Begin/EndMode3D pass, after SetLighting.
	// Returns the number of draw calls and instances issued.
	virtual BatchStats SubmitBatch(std::span<const RenderCommand> commands) = 0;

	// Upload a dynamic mesh built from vertices, indices, per-vertex colors, and optional UV
	// coordinates. When `uvs` is empty, all tex-coords default to (0,0).
	// Returns a handle to the GPU mesh, or -1 on failure.
	virtual int UploadDynamicMesh(
		const std::vector<glm::vec3>& vertices,
		const std::vector<uint32_t>& indices,
		const std::vector<glm::vec4>& colors,
		const std::vector<glm::vec2>& uvs
	) = 0;
	virtual void UnloadDynamicMesh(int handle) = 0;
	virtual void DrawDynamicMesh(int handle, const glm::mat4& transform, const DrawMaterial& material) = 0;
	virtual void UpdateDynamicMeshUVs(int handle, const std::vector<glm::vec2>& uvs) = 0;
	virtual void UpdateDynamicMeshColors(int handle, const std::vector<glm::vec4>& colors) = 0;

	// ── Shaders ──
	// Where shader files live. One file serves every target: the backend prepends the target's #version and precision
	// and expands `#include "file"` lines (shader_source.hpp).
	[[nodiscard]] virtual std::string ShaderDirectory() const = 0;
	// A shader that includes lighting.glsl is fed the scene lighting like the built-in lit shaders.
	virtual int LoadShader(const std::vector<ShaderStage>& stages) = 0;
	virtual void UnloadShader(int handle) = 0;

	// ── Assets ──
	virtual int LoadMesh(std::string_view path) = 0;    // loads a model file, returns handle or -1
	// Local-space bounds of a loaded model in its bind pose, for culling. Empty for an invalid or unloaded handle, and
	// for a model with no vertices: a caller can't cull it.
	[[nodiscard]] virtual std::optional<BoundingSphere> MeshBounds(int handle) const = 0;
	virtual int LoadTexture(std::string_view path) = 0; // loads an image file, returns handle or -1
	// Upload a texture from raw RGBA8 pixel data (width × height × 4 bytes). Returns a handle or -1.
	// Use UpdateTexture to replace the pixels later without allocating a new GPU resource.
	virtual int UploadTexture(int width, int height, const std::vector<uint8_t>& rgba) = 0;
	// Replace the pixel data of a previously uploaded texture. `rgba` must be the same dimensions.
	virtual void UpdateTexture(int handle, const std::vector<uint8_t>& rgba) = 0;
	// Free a previously loaded resource. Safe to call with an out-of-range or already-unloaded
	// handle (no-op). Handles are not reused, so the freed slot stays valid-but-empty.
	virtual void UnloadMesh(int handle) = 0;
	// Skeletal animation sets (the clips of a glTF/IQM/M3D file). Returns a handle or -1.
	virtual int LoadSkeletalAnimationSet(std::string_view path) = 0;
	virtual void UnloadSkeletalAnimationSet(int set) = 0;
	[[nodiscard]] virtual int SkeletalClipCount(int set) const = 0;
	[[nodiscard]] virtual std::string SkeletalClipName(int set, int clip) const = 0;
	// Clip length in seconds: the backend's frame count times 17 ms.
	[[nodiscard]] virtual float SkeletalClipDuration(int set, int clip) const = 0;
	// Draws loaded model `mesh` GPU-skinned to `pose` of animation set `set`, lit like DrawMesh. Draws are
	// immediate, so two entities sharing one model can be at different poses in the same frame. A model with
	// more joints than the skinning shader supports (64) logs one error and draws in its bind pose.
	virtual void DrawSkinnedMesh(
		int mesh,
		int set,
		const SkeletalPose& pose,
		const glm::mat4& transform,
		const DrawMaterial& material
	) = 0;
	virtual void UnloadTexture(int handle) = 0;
	// Configure filtering / wrap mode on an already-loaded texture.
	virtual void SetTextureFilter(int handle, bool linear) = 0; // false = NEAREST (default)
	virtual void SetTextureWrap(int handle, bool clamp) = 0;    // true = CLAMP_TO_EDGE

	// ── Audio ──
	virtual int LoadSound(std::string_view path) = 0; // returns handle, or -1
	virtual void UnloadSound(int handle) = 0;
	virtual void PlaySound(int handle) = 0;
	// Pitch (and speed) multiplier applied to the sound's next plays; 1 is unchanged.
	virtual void SetSoundPitch(int handle, float pitch) = 0;
	// Volume (0..1) applied to the sound's next plays; 1 is as recorded.
	virtual void SetSoundVolume(int handle, float volume) = 0;

	// Streamed music (one decoded chunk at a time, for long tracks). LoadMusic returns a handle or -1
	// and deduplicates by path. PlayMusic restarts the track from the start; `loop` makes it wrap.
	// UpdateMusic refills the stream's buffers and must be called every frame while it plays.
	// StopMusic and UnloadMusic with a bad handle are no-ops.
	virtual int LoadMusic(std::string_view path) = 0;
	virtual void UnloadMusic(int handle) = 0;
	virtual void PlayMusic(int handle, bool loop) = 0;
	virtual void StopMusic(int handle) = 0;
	virtual void UpdateMusic(int handle) = 0;
	virtual void SetMusicVolume(int handle, float volume) = 0; // 0..1

	// ── Procedural audio ──
	// Starts the single procedural output stream (mono f32 at audio::kSynthSampleRate), pulled by
	// the audio device straight from `source`->Render() on the audio thread. Replaces any running
	// source. `source` must outlive the matching StopSynth() (or Shutdown); once StopSynth returns,
	// Render() is guaranteed not to be running. No-op when the audio device is unavailable.
	virtual void StartSynth(audio::SynthSource* source) = 0;
	virtual void StopSynth() = 0;

	// ── Persistence (save data) ──
	// A minimal key-value blob store for save data, keyed by slot name. Desktop and headless store each
	// slot as a file under a saves directory (FileSaveStore, written atomically); web uses browser
	// localStorage. `name` should be a simple identifier (letters/digits/-/_) with no path separators.
	// ReadSave returns "" for a missing slot; ListSaves returns the slot names (without extension), sorted.
	virtual void WriteSave(std::string_view name, std::string_view data) = 0;
	[[nodiscard]] virtual std::string ReadSave(std::string_view name) const = 0;
	[[nodiscard]] virtual bool HasSave(std::string_view name) const = 0;
	virtual void DeleteSave(std::string_view name) = 0;
	[[nodiscard]] virtual std::vector<std::string> ListSaves() const = 0;
};

} // namespace engine::platform
