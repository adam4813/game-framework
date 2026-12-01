#pragma once

#include "engine/platform/file_save_store.hpp"
#include "engine/platform/platform.hpp"

namespace engine::platform {

// Raylib-backed Platform implementation. Raylib headers are included only in
// the matching .cpp so raylib types never leak into the rest of the codebase.
class RaylibBackend final : public Platform {
public:
	void Init(int width, int height, std::string_view title) override;
	[[nodiscard]] bool ShouldClose() const override;
	[[nodiscard]] bool HasWindow() const override { return true; }
	void Shutdown() override;
	[[nodiscard]] int Width() const override;
	[[nodiscard]] int Height() const override;
	void SetFullscreen(bool fullscreen) override;
	[[nodiscard]] bool IsFullscreen() const override;
	[[nodiscard]] float DeltaTime() const override;
	[[nodiscard]] double Time() const override;
	[[nodiscard]] std::string AssetDirectory() const override;
	[[nodiscard]] int Fps() const override;
	void SetFrameRate(const FrameRate& rate) override;

	void BeginFrame(Rgba clear) override;
	void EndFrame() override;

	[[nodiscard]] glm::vec2 MousePosition() const override;
	[[nodiscard]] glm::vec2 MouseDelta() const override;
	[[nodiscard]] glm::vec2 MouseDeltaRaw() const override;
	void SetCursorLocked(bool locked) override;
	[[nodiscard]] bool IsCursorLocked() const override;
	[[nodiscard]] glm::vec2 MouseWheel() const override;
	[[nodiscard]] bool MousePressed(MouseButton button) const override;
	[[nodiscard]] bool MouseReleased(MouseButton button) const override;
	[[nodiscard]] bool MouseDown(MouseButton button) const override;
	[[nodiscard]] bool IsKeyDown(int key_code) const override;
	[[nodiscard]] bool IsKeyPressedRepeat(int key_code) const override;
	[[nodiscard]] bool IsMouseButtonDown(int button) const override;
	[[nodiscard]] int CharInput() const override;
	[[nodiscard]] std::string TextInput() const override;

	[[nodiscard]] DebugUi& GetDebugUi() override;
	void DrawDebugUi() override;

	void DrawRect(Rect r, Rgba c) override;
	void DrawRectLines(Rect r, float thickness, Rgba c) override;
	void DrawRoundedRect(Rect r, float roundness, Rgba c) override;
	void DrawRoundedRectLines(Rect r, float roundness, float thickness, Rgba c) override;
	void DrawText(std::string_view text, float x, float y, float size, Rgba c) override;
	[[nodiscard]] float MeasureText(std::string_view text, float size) const override;
	bool SetTextFont(std::string_view path) override;
	void DrawLine(glm::vec2 a, glm::vec2 b, float thickness, Rgba c) override;
	void DrawCircle(glm::vec2 center, float radius, Rgba c) override;
	void DrawTexturedRect(int texture, Rect src, Rect dest, Rgba tint) override;
	[[nodiscard]] glm::vec2 TextureSize(int handle) const override;
	void BeginScissor(Rect r) override;
	void EndScissor() override;

	void BeginMode3D(const Camera3DParams& camera) override;
	void EndMode3D() override;
	LightingStats SetLighting(const LightParams& lighting, std::span<const PointLightParams> point_lights) override;
	void SetOcclusionFade(const OcclusionFadeParams& fade) override;
	void DrawCube(const glm::mat4& transform, glm::vec3 size, const DrawMaterial& material) override;
	void DrawLine3D(glm::vec3 from, glm::vec3 to, Rgba color) override;
	void DrawSphere(const glm::mat4& transform, float radius, const DrawMaterial& material) override;
	void DrawQuad(const glm::mat4& transform, glm::vec2 size, const DrawMaterial& material) override;
	void DrawCapsule(const glm::mat4& transform, float radius, float height, const DrawMaterial& material) override;
	void DrawMesh(int handle, const glm::mat4& transform, const DrawMaterial& material) override;

	[[nodiscard]] int PrimitiveMesh(PrimitiveShape shape) const override;
	[[nodiscard]] std::optional<BoundingSphere> MeshBounds(int handle) const override;
	BatchStats SubmitBatch(std::span<const RenderCommand> commands) override;

	int UploadDynamicMesh(
		const std::vector<glm::vec3>& vertices,
		const std::vector<uint32_t>& indices,
		const std::vector<glm::vec4>& colors,
		const std::vector<glm::vec2>& uvs
	) override;
	void UnloadDynamicMesh(int handle) override;
	void DrawDynamicMesh(int handle, const glm::mat4& transform, const DrawMaterial& material) override;
	void UpdateDynamicMeshUVs(int handle, const std::vector<glm::vec2>& uvs) override;
	void UpdateDynamicMeshColors(int handle, const std::vector<glm::vec4>& colors) override;

	[[nodiscard]] std::string ShaderDirectory() const override;
	int LoadShader(const std::vector<ShaderStage>& stages) override;
	void UnloadShader(int handle) override;

	int LoadMesh(std::string_view path) override;
	int LoadTexture(std::string_view path) override;
	int UploadTexture(int width, int height, const std::vector<uint8_t>& rgba) override;
	void UpdateTexture(int handle, const std::vector<uint8_t>& rgba) override;
	void UnloadMesh(int handle) override;
	int LoadSkeletalAnimationSet(std::string_view path) override;
	void UnloadSkeletalAnimationSet(int set) override;
	[[nodiscard]] int SkeletalClipCount(int set) const override;
	[[nodiscard]] std::string SkeletalClipName(int set, int clip) const override;
	[[nodiscard]] float SkeletalClipDuration(int set, int clip) const override;
	void DrawSkinnedMesh(
		int mesh,
		int set,
		const SkeletalPose& pose,
		const glm::mat4& transform,
		const DrawMaterial& material
	) override;
	void UnloadTexture(int handle) override;
	void SetTextureFilter(int handle, bool linear) override;
	void SetTextureWrap(int handle, bool clamp) override;

	int LoadSound(std::string_view path) override;
	void UnloadSound(int handle) override;
	void PlaySound(int handle) override;
	void SetSoundPitch(int handle, float pitch) override;
	void SetSoundVolume(int handle, float volume) override;
	int LoadMusic(std::string_view path) override;
	void UnloadMusic(int handle) override;
	void PlayMusic(int handle, bool loop) override;
	void StopMusic(int handle) override;
	void UpdateMusic(int handle) override;
	void SetMusicVolume(int handle, float volume) override;

	void StartSynth(audio::SynthSource* source) override;
	void StopSynth() override;

	void WriteSave(std::string_view name, std::string_view data) override;
	[[nodiscard]] std::string ReadSave(std::string_view name) const override;
	[[nodiscard]] bool HasSave(std::string_view name) const override;
	void DeleteSave(std::string_view name) override;
	[[nodiscard]] std::vector<std::string> ListSaves() const override;

private:
#if !defined(__EMSCRIPTEN__)
	FileSaveStore saves_{DefaultSaveDirectory()}; // the web build saves to localStorage instead
#endif
};

} // namespace engine::platform
