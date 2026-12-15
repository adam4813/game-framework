#pragma once

#include <cstdint>

#include <webgpu/webgpu_cpp.h>

#include "gpu.hpp"

namespace engine::gfx {

// A window's graphics surface: the texture each Frame is drawn into, sized to the window and shown when the Frame ends.
// The window that made it (window::SdlWindow) keeps it sized and paced; the Renderer acquires its texture and draws.
// Its format is the first 8-bit non-sRGB one the surface offers, so colors reach the screen as written, as raylib's do.
//
// An offscreen surface (Offscreen) stands in for a window where nothing is shown: the image tests draw a Frame into it
// and copy its texture back.
class Surface {
public:
	// An offscreen surface's format: 8-bit, non-sRGB, as a window's usually is.
	static constexpr wgpu::TextureFormat kOffscreenFormat = wgpu::TextureFormat::RGBA8Unorm;

	Surface() = default; // no surface: Acquire returns null
	Surface(wgpu::Surface surface, const Gpu& gpu);
	// A surface with no window: Acquire always returns the same kOffscreenFormat texture of `width` x `height`, which
	// can be copied from (CopySrc), and Present does nothing. Configure resizes it.
	[[nodiscard]] static Surface Offscreen(const Gpu& gpu, uint32_t width, uint32_t height);
	~Surface();
	Surface(const Surface&) = delete;
	Surface& operator=(const Surface&) = delete;
	// Moves leave the source with no surface; assigning over a configured surface unconfigures it first.
	Surface(Surface&& other) noexcept;
	Surface& operator=(Surface&& other) noexcept;

	// Sizes the surface in pixels and sets how Frames are shown: `vsync` waits for the display, otherwise it shows each
	// Frame at once where the surface can (a browser always waits). A size of 0 (a minimized window) leaves it
	// unconfigured until a real size comes. Does nothing when neither changed.
	void Configure(uint32_t width, uint32_t height, bool vsync);

	// The texture to draw this Frame into, or null when there's none (no size, or the surface needs configuring again,
	// which this does): draw nothing this Frame.
	[[nodiscard]] wgpu::Texture Acquire();
	// Shows what was drawn into the texture Acquire returned. Does nothing when it returned null.
	void Present();

	[[nodiscard]] wgpu::TextureFormat Format() const { return format_; }

private:
	void Reconfigure();
	void Swap(Surface& other) noexcept;

	wgpu::Surface surface_;
	wgpu::Device device_;
	wgpu::TextureFormat format_{wgpu::TextureFormat::Undefined};
	wgpu::PresentMode immediateMode_{wgpu::PresentMode::Fifo}; // the best non-waiting mode the surface offers
	uint32_t width_{0};
	uint32_t height_{0};
	bool vsync_{true};
	bool configured_{false};
	bool acquired_{false};
	bool offscreen_{false};
	wgpu::Texture texture_; // an offscreen surface's texture
};

} // namespace engine::gfx
