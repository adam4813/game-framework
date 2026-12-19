#pragma once

#include <memory>
#include <sstream>
#include <string>

#include <spdlog/pattern_formatter.h>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

namespace test_support {

// Captures what the default logger writes for one test ("[level] text" lines), then restores the previous logger.
// Make it before the world: a world's logger copies the default logger's sinks as the world is made.
class ScopedDefaultLogger {
public:
	ScopedDefaultLogger() : previous_(spdlog::default_logger()) {
		const auto sink = std::make_shared<spdlog::sinks::ostream_sink_st>(out_);
		const auto logger = std::make_shared<spdlog::logger>("default", sink);
		logger->set_formatter(
			std::make_unique<spdlog::pattern_formatter>("[%l] %v", spdlog::pattern_time_type::local, "\n")
		);
		spdlog::set_default_logger(logger);
	}
	~ScopedDefaultLogger() { spdlog::set_default_logger(previous_); }

	ScopedDefaultLogger(const ScopedDefaultLogger&) = delete;
	ScopedDefaultLogger& operator=(const ScopedDefaultLogger&) = delete;
	ScopedDefaultLogger(ScopedDefaultLogger&&) = delete;
	ScopedDefaultLogger& operator=(ScopedDefaultLogger&&) = delete;

	[[nodiscard]] std::string Output() const { return out_.str(); }

private:
	std::shared_ptr<spdlog::logger> previous_;
	std::ostringstream out_;
};

} // namespace test_support
