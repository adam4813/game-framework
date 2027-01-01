#pragma once

#include <string>
#include <vector>

#include <nlohmann/json_fwd.hpp>

#include "actions.hpp"

namespace engine::input {

// Reads a `bindings` array. What can't be read is skipped, with a message appended to `problems` for the caller to log
// with the file or Action it came from.
[[nodiscard]] ActionBindings ParseBindings(const nlohmann::json& j, std::vector<std::string>& problems);

} // namespace engine::input
