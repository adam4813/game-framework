#include "gpu_messages.hpp"

#include <format>

namespace engine::gfx {

std::string_view GpuApiName() {
#if defined(_WIN32)
	return "Direct3D 12";
#elif defined(__APPLE__)
	return "Metal";
#else
	return "Vulkan";
#endif
}

std::string NoHardwareAdapterMessage(const std::string_view reason) {
	return std::format(
		"This computer has no GPU that supports {} ({}). The game can run on the CPU instead, but it will be slow.",
		GpuApiName(),
		reason
	);
}

std::string NoAdapterMessage(const std::string_view reason) {
	return std::format("This game needs a GPU with {}. ({})", GpuApiName(), reason);
}

std::string RecoveryFailedMessage(const std::string_view reason) {
	return std::format("Graphics stopped working. ({})", reason);
}

} // namespace engine::gfx
