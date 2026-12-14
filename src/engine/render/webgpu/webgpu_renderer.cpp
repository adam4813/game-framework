#include "webgpu_renderer.hpp"

#include <utility>

#include "engine/profiling/profiling.hpp"

namespace engine::render {

namespace {

constexpr double kChannelMax = 255.0; // an Rgba channel at full

wgpu::Color ToColor(const core::Rgba color) {
	return {
		.r = color.r / kChannelMax,
		.g = color.g / kChannelMax,
		.b = color.b / kChannelMax,
		.a = color.a / kChannelMax,
	};
}

} // namespace

WebGpuRenderer::WebGpuRenderer(gfx::Gpu gpu, gfx::Surface& surface) :
		gpu_(std::move(gpu)), surface_(surface)
#ifdef ENGINE_DEBUG_UI
		,
		debug_ui_(gpu_.device, surface.Format())
#endif
		,
		timer_(gpu_) {
	if (timer_.Supported()) {
#if defined(__EMSCRIPTEN__)
		stats_.gpu_timing = GpuTiming::Coarse; // browsers round timestamps to 100 us
#else
		stats_.gpu_timing = GpuTiming::Precise;
#endif
	}
}

void WebGpuRenderer::Render(const RenderFrame& frame) {
	profiling::Zone _zone{"Renderer::Render"};
	gpu_.instance.ProcessEvents(); // runs the device's callbacks: errors, loss, finished work, timestamp readbacks

	stats_.gpu_passes.clear();
	for (const auto& time : timer_.TakeLatest()) {
		stats_.gpu_passes.push_back({.pass = time.pass, .ms = time.ms});
	}

	const wgpu::Texture target = surface_.Acquire();
	if (!target) {
		return;
	}
	timer_.BeginFrame();
	const wgpu::RenderPassColorAttachment color{
		.view = target.CreateView(),
		.loadOp = wgpu::LoadOp::Clear,
		.storeOp = wgpu::StoreOp::Store,
		.clearValue = ToColor(frame.settings.clear_color),
	};
	const wgpu::RenderPassDescriptor pass_descriptor{
		.colorAttachmentCount = 1,
		.colorAttachments = &color,
		.timestampWrites = timer_.TimePass("surface"),
	};

	const wgpu::CommandEncoder encoder = gpu_.device.CreateCommandEncoder();
	const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&pass_descriptor);
#ifdef ENGINE_DEBUG_UI
	debug_ui_.Draw(frame.debug_ui, pass);
#endif
	pass.End();
	timer_.Resolve(encoder);
	const wgpu::CommandBuffer commands = encoder.Finish();
	gpu_.queue.Submit(1, &commands);
	timer_.Submitted();
}

} // namespace engine::render
