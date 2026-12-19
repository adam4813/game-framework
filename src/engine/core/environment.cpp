#include "environment.hpp"

#include <cstdlib>

namespace engine::core {

std::optional<std::string> ReadEnv(const char* name) {
#if defined(_WIN32)
	char* buffer = nullptr;
	size_t length = 0;
	if (_dupenv_s(&buffer, &length, name) != 0 || buffer == nullptr) {
		return std::nullopt;
	}
	std::string value{buffer};
	std::free(buffer);
	return value;
#else
	const char* value = std::getenv(name);
	return value != nullptr ? std::optional<std::string>{value} : std::nullopt;
#endif
}

} // namespace engine::core
