#pragma once

#include <atomic>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <system_error>

namespace test_support {

// A scratch directory `<temp>/<name>_<run>_<n>`, removed when the test ends. ctest runs each test in its own process,
// several at once: the run number keeps two processes apart, and the count two directories of one process.
// It is not created until something is written into it, so a test can check that nothing was.
class TempDirectory {
public:
	explicit TempDirectory(const std::string& name) : root_(std::filesystem::temp_directory_path() / Unique(name)) {}
	~TempDirectory() {
		std::error_code ignored; // a file still open must not end the test run
		std::filesystem::remove_all(root_, ignored);
	}

	TempDirectory(const TempDirectory&) = delete;
	TempDirectory& operator=(const TempDirectory&) = delete;
	TempDirectory(TempDirectory&&) = delete;
	TempDirectory& operator=(TempDirectory&&) = delete;

	// Write `text` to `relative` under the directory, creating any folders on the way.
	void Write(const std::string& relative, const std::string& text) const {
		const auto path = root_ / relative;
		std::filesystem::create_directories(path.parent_path());
		std::ofstream(path, std::ios::binary) << text;
	}

	[[nodiscard]] const std::filesystem::path& Path() const { return root_; }
	[[nodiscard]] std::string Path(const std::string& relative) const { return (root_ / relative).string(); }

private:
	static std::string Unique(const std::string& name) {
		static const unsigned run = std::random_device{}();
		static std::atomic<int> counter{0};
		return name + "_" + std::to_string(run) + "_" + std::to_string(counter++);
	}

	std::filesystem::path root_;
};

} // namespace test_support
