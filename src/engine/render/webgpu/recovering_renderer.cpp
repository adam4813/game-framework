#include "recovering_renderer.hpp"

#include <chrono>
#include <utility>

#include <spdlog/spdlog.h>

namespace engine::render {

namespace {

// Seconds on the steady clock, for the policy and the recovery time.
double Now() {
	return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

RecoveringRenderer::RecoveringRenderer(std::unique_ptr<WebGpuRenderer> renderer, Restart restart, Failed failed) :
		renderer_(std::move(renderer)), restart_(std::move(restart)), onFailed_(std::move(failed)) {}

void RecoveringRenderer::Render(const RenderFrame& frame) {
	if (failed_) {
		return;
	}
	const double now = Now();
	if (renderer_) {
		std::optional<std::string> lost = renderer_->DeviceLost();
		if (!lost) {
			Draw(frame, now);
			return;
		}
		// Gone before the next device comes: its GPU resources are dead, and the CPU copies it keeps go with them.
		renderer_.reset();
		lossReason_ = *std::move(lost);
		attemptError_.clear();
		lostAt_ = now;
		policy_.Lost(now);
	}
	Recover(now);
	if (renderer_) {
		Draw(frame, now);
	}
}

void RecoveringRenderer::Recover(const double now) {
	switch (policy_.Next(now)) {
	case gfx::DeviceLossPolicy::Step::Wait: return;
	case gfx::DeviceLossPolicy::Step::Fail:
		GiveUp(attemptError_.empty() ? lossReason_ : attemptError_);
		return;
	case gfx::DeviceLossPolicy::Step::Attempt: break;
	}
	auto restarted = restart_();
	if (!restarted) {
		spdlog::warn("[render] No new GPU device after the loss: {}", restarted.error());
		attemptError_ = std::move(restarted.error());
		policy_.AttemptFailed(now);
		if (policy_.Next(now) == gfx::DeviceLossPolicy::Step::Fail) {
			GiveUp(attemptError_);
		}
		return;
	}
	if (*restarted == nullptr) {
		return; // still coming: asked again next Frame
	}
	renderer_ = *std::move(restarted);
	policy_.Recovered();
	warming_ = true;
	restartedAt_ = now;
}

void RecoveringRenderer::Draw(const RenderFrame& frame, const double now) {
	if (warming_) {
		if (renderer_->Compiling() && now - restartedAt_ < kWarmUpLimit) {
			return; // the window keeps its last image a little longer
		}
		warming_ = false;
		spdlog::warn(
			"[render] The GPU device was lost ({}); recovered on a new one in {:.0f} ms",
			lossReason_,
			(Now() - lostAt_) * 1000.0 // the new device, the Renderer's start-up and its shaders included
		);
	}
	renderer_->Render(frame);
}

void RecoveringRenderer::GiveUp(const std::string_view reason) {
	failed_ = true;
	renderer_.reset();
	spdlog::error("[render] Graphics stopped working: the GPU device was lost and didn't come back ({})", reason);
	if (onFailed_) {
		onFailed_(reason);
	}
}

const RenderStats& RecoveringRenderer::Stats() const { return renderer_ ? renderer_->Stats() : idleStats_; }

void RecoveringRenderer::ForceDeviceLoss() {
	if (renderer_) {
		renderer_->ForceDeviceLoss();
	}
}

} // namespace engine::render
