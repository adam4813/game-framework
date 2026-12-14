#include "surface.hpp"

#include <algorithm>
#include <span>
#include <utility>

#include <spdlog/spdlog.h>

namespace engine::gfx {

namespace {

// The first of the surface's formats that writes colors unchanged; the surface's own first choice if none does.
wgpu::TextureFormat PickFormat(const std::span<const wgpu::TextureFormat> formats) {
	const auto plain = std::ranges::find_if(formats, [](const wgpu::TextureFormat format) {
		return format == wgpu::TextureFormat::BGRA8Unorm || format == wgpu::TextureFormat::RGBA8Unorm;
	});
	if (plain != formats.end()) {
		return *plain;
	}
	return formats.empty() ? wgpu::TextureFormat::BGRA8Unorm : formats.front();
}

// Immediate (may tear), else Mailbox (doesn't tear, drops Frames), else Fifo, the one every surface has.
wgpu::PresentMode PickImmediateMode(const std::span<const wgpu::PresentMode> modes) {
	for (const auto wanted : {wgpu::PresentMode::Immediate, wgpu::PresentMode::Mailbox}) {
		if (std::ranges::contains(modes, wanted)) {
			return wanted;
		}
	}
	return wgpu::PresentMode::Fifo;
}

} // namespace

Surface::Surface(wgpu::Surface surface, const Gpu& gpu) : surface_(std::move(surface)), device_(gpu.device) {
	wgpu::SurfaceCapabilities capabilities;
	surface_.GetCapabilities(gpu.adapter, &capabilities);
	format_ = PickFormat({capabilities.formats, capabilities.formatCount});
	immediateMode_ = PickImmediateMode({capabilities.presentModes, capabilities.presentModeCount});
}

Surface::~Surface() {
	if (configured_) {
		surface_.Unconfigure();
	}
}

void Surface::Configure(const uint32_t width, const uint32_t height, const bool vsync) {
	if (configured_ && width == width_ && height == height_ && vsync == vsync_) {
		return;
	}
	width_ = width;
	height_ = height;
	vsync_ = vsync;
	Reconfigure();
}

void Surface::Reconfigure() {
	if (!surface_) {
		return;
	}
	if (width_ == 0 || height_ == 0) {
		if (configured_) {
			surface_.Unconfigure();
			configured_ = false;
		}
		return;
	}
	const wgpu::SurfaceConfiguration configuration{
		.device = device_,
		.format = format_,
		.usage = wgpu::TextureUsage::RenderAttachment,
		.width = width_,
		.height = height_,
		.alphaMode = wgpu::CompositeAlphaMode::Opaque,
		.presentMode = vsync_ ? wgpu::PresentMode::Fifo : immediateMode_,
	};
	surface_.Configure(&configuration);
	configured_ = true;
}

wgpu::Texture Surface::Acquire() {
	acquired_ = false;
	if (!configured_) {
		return {};
	}
	wgpu::SurfaceTexture current;
	surface_.GetCurrentTexture(&current);
	switch (current.status) {
	case wgpu::SurfaceGetCurrentTextureStatus::SuccessOptimal:
	case wgpu::SurfaceGetCurrentTextureStatus::SuccessSuboptimal: acquired_ = true; return current.texture;
	case wgpu::SurfaceGetCurrentTextureStatus::Outdated:
	case wgpu::SurfaceGetCurrentTextureStatus::Lost:
		Reconfigure(); // the window changed under it; the next Frame draws
		return {};
	case wgpu::SurfaceGetCurrentTextureStatus::Timeout: return {};
	default:
		spdlog::error("WebGPU surface gave no texture (status {})", static_cast<int>(current.status));
		return {};
	}
}

void Surface::Present() {
	if (!acquired_) {
		return;
	}
	acquired_ = false;
#if !defined(__EMSCRIPTEN__)
	// The browser shows the canvas when the animation frame ends; emdawnwebgpu aborts on a present.
	surface_.Present();
#endif
}

} // namespace engine::gfx
