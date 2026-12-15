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
{
}

void WebGpuRenderer::Render(const RenderFrame& frame) {
	profiling::Zone _zone{"Renderer::Render"};
	gpu_.instance.ProcessEvents(); // runs the device's callbacks: errors, loss, finished work

	const wgpu::Texture target = surface_.Acquire();
	if (!target) {
		return;
	}
	const wgpu::RenderPassColorAttachment color{
		.view = target.CreateView(),
		.loadOp = wgpu::LoadOp::Clear,
		.storeOp = wgpu::StoreOp::Store,
		.clearValue = ToColor(frame.settings.clear_color),
	};
	const wgpu::RenderPassDescriptor pass_descriptor{.colorAttachmentCount = 1, .colorAttachments = &color};

	const wgpu::CommandEncoder encoder = gpu_.device.CreateCommandEncoder();
	const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&pass_descriptor);
#ifdef ENGINE_DEBUG_UI
	debug_ui_.Draw(frame.debug_ui, pass);
#endif
	pass.End();
	const wgpu::CommandBuffer commands = encoder.Finish();
	gpu_.queue.Submit(1, &commands);
}

} // namespace engine::render
