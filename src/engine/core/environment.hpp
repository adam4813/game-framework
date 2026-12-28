#pragma once

#include <optional>
#include <string>

namespace engine::core {

// An environment variable's value, or nullopt when it is unset. Reads it the way Windows' CRT doesn't deprecate.
[[nodiscard]] std::optional<std::string> ReadEnv(const char* name);

} // namespace engine::core
