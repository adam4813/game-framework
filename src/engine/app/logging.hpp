#pragma once

#include <string>

namespace engine {

// Sends spdlog and the Flecs log to the console and to `log_file` (truncated), and installs the Flecs system zones.
// The first thing RunApp and RunHeadless do, before the world exists.
void InstallLogging(const std::string& log_file);

} // namespace engine
