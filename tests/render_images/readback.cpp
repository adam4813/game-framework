#include "readback.hpp"

#include <cstring>

#include "test_gpu.hpp"

namespace render_images {

namespace {

constexpr uint32_t kBytesPerPixel = 4;
constexpr uint32_t kRowAlignment = 256; // WebGPU's bytesPerRow alignment for a texture-to-buffer copy
constexpr int kMaxWaits = 100000;       // PumpGpu calls before a readback gives up

} // namespace

std::expected<Image, std::string> ReadTexture(const engine::gfx::Gpu& gpu, const wgpu::Texture& texture) {
	const uint32_t width = texture.GetWidth();
	const uint32_t height = texture.GetHeight();
	const uint32_t row = width * kBytesPerPixel;
	const uint32_t padded_row = (row + kRowAlignment - 1) / kRowAlignment * kRowAlignment;
	const wgpu::BufferDescriptor descriptor{
		.usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead,
		.size = uint64_t{padded_row} * height,
	};
	const wgpu::Buffer buffer = gpu.device.CreateBuffer(&descriptor);
	const wgpu::CommandEncoder encoder = gpu.device.CreateCommandEncoder();
	const wgpu::TexelCopyTextureInfo source{.texture = texture};
	const wgpu::TexelCopyBufferInfo destination{
		.layout = {.bytesPerRow = padded_row, .rowsPerImage = height},
		.buffer = buffer,
	};
	const wgpu::Extent3D size{.width = width, .height = height};
	encoder.CopyTextureToBuffer(&source, &destination, &size);
	const wgpu::CommandBuffer commands = encoder.Finish();
	gpu.queue.Submit(1, &commands);

	bool done = false;
	bool mapped = false;
	buffer.MapAsync(
		wgpu::MapMode::Read,
		0,
		descriptor.size,
		wgpu::CallbackMode::AllowProcessEvents,
		[&](const wgpu::MapAsyncStatus status, wgpu::StringView) {
			done = true;
			mapped = status == wgpu::MapAsyncStatus::Success;
		}
	);
	for (int i = 0; i < kMaxWaits && !done; ++i) {
		PumpGpu(gpu);
	}
	if (!mapped) {
		return std::unexpected(done ? "the readback buffer failed to map" : "the readback never finished");
	}
	const auto* bytes = static_cast<const uint8_t*>(buffer.GetConstMappedRange(0, descriptor.size));
	Image image{.width = static_cast<int>(width), .height = static_cast<int>(height)};
	image.rgba.resize(static_cast<size_t>(row) * height);
	for (uint32_t y = 0; y < height; ++y) {
		std::memcpy(image.rgba.data() + static_cast<size_t>(y) * row, bytes + static_cast<size_t>(y) * padded_row, row);
	}
	buffer.Unmap();
	return image;
}

} // namespace render_images
