#pragma once

#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include "engine/gfx/gfx.hpp"
#include "engine/render/renderer.hpp"
#include "webgpu_renderer.hpp"

namespace engine::render {

// The Renderer the WebGPU build runs (#149, section 9): a WebGpuRenderer, made again on a new device when its GPU
// device is lost, so a driver reset doesn't end the game. The new one starts with no GPU resources and uploads every
// Asset again from the next RenderFrame's asset list (ADR 0012), re-skinning every model and rebuilding the font
// atlases and surface pipelines. Nothing shows meanwhile: no Frame is drawn until the new one's own shaders compiled
// (WebGpuRenderer::Compiling, a browser's take a few Frames; kWarmUpLimit at most), so the window keeps its last image,
// and the world keeps ticking. One warning names the loss and how long recovery took.
//
// gfx::DeviceLossPolicy decides when to try (at once, then about 1 s after a failed attempt) and when to give up (3
// failed attempts, or more than 3 losses in 60 s). An attempt whose device hasn't come in kRestartLimit failed. Giving up logs an error, calls `failed` with the reason once and
// draws nothing from then on; it never crashes or switches to the software adapter.
class RecoveringRenderer final : public Renderer {
public:
	// A WebGpuRenderer on a new device, or null while the device is still coming (the web asks the browser, which
	// answers a Frame or more later), or why there is none. Called from Render while recovering, once a Frame at most.
	using Restart = std::function<std::expected<std::unique_ptr<WebGpuRenderer>, std::string>()>;
	using Failed = std::function<void(std::string_view reason)>;

	// The longest a new WebGpuRenderer waits for its shaders before drawing anyway, in seconds.
	static constexpr double kWarmUpLimit = 2.0;
	// The longest an attempt waits for a device still coming (the web's), in seconds, before it counts as failed.
	static constexpr double kRestartLimit = 5.0;

	RecoveringRenderer(std::unique_ptr<WebGpuRenderer> renderer, Restart restart, Failed failed);

	void Render(const RenderFrame& frame) override;
	[[nodiscard]] const RenderStats& Stats() const override;
	bool ForceDeviceLoss() override;

	// Whether recovery gave up: rendering has stopped for good.
	[[nodiscard]] bool HasFailed() const { return failed_; }

private:
	// Tries for a new device, as the policy says.
	void Recover(double now);
	// Draws `frame` with renderer_, unless it is new and still compiling.
	void Draw(const RenderFrame& frame, double now);
	void GiveUp(std::string_view reason);

	std::unique_ptr<WebGpuRenderer> renderer_; // null while recovering, and after giving up
	Restart restart_;
	Failed onFailed_;
	gfx::DeviceLossPolicy policy_;
	std::string lossReason_;   // why the device was lost, for the warning
	std::string attemptError_; // why the last attempt found no device, for giving up
	double lostAt_{0.0};
	double restartedAt_{0.0};
	double attemptStartedAt_{0.0};
	bool attempting_{false}; // an attempt's device is still coming
	bool warming_{false};    // renderer_ is new and hasn't drawn yet
	bool failed_{false};
	RenderStats idleStats_; // what Stats says while no WebGpuRenderer draws: nothing drawn
};

} // namespace engine::render
