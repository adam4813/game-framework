// The engine's folders form layers: each depends only on those below it. A loop between folders fails here, with the
// includes that close it.

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

// For each folder, the other folders it includes, each with one include that does ("file:line").
using Includes = std::map<std::string, std::map<std::string, std::string>>;

// Adds the includes of `text`, the source file `file` in `folder`.
void ReadIncludes(std::istream& text, const std::string& folder, const std::string& file, Includes& includes) {
	constexpr std::string_view kPrefix = "#include \"engine/";
	std::string line;
	for (int number = 1; std::getline(text, line); ++number) {
		if (!line.starts_with(kPrefix)) {
			continue;
		}
		const std::string path = line.substr(kPrefix.size());
		const size_t slash = path.find('/');
		if (slash == std::string::npos) {
			continue; // engine.hpp and engine_context.hpp sit above every folder
		}
		if (const std::string target = path.substr(0, slash); target != folder) {
			includes[folder].try_emplace(target, std::format("{}:{}", file, number));
		}
	}
}

Includes ReadEngine(const fs::path& engine) {
	Includes includes;
	for (const auto& entry : fs::recursive_directory_iterator{engine}) {
		const fs::path file = entry.path().lexically_relative(engine);
		const auto extension = file.extension();
		if (!file.has_parent_path() || (extension != ".hpp" && extension != ".cpp")) {
			continue;
		}
		std::ifstream text{entry.path()};
		ReadIncludes(text, file.begin()->string(), file.generic_string(), includes);
	}
	return includes;
}

// Walks from `folder`; on reaching one already in `path`, the loop from there on.
std::vector<std::string> LoopFrom(
	const std::string& folder,
	const Includes& includes,
	std::vector<std::string>& path,
	std::set<std::string>& done
) {
	if (const auto start = std::ranges::find(path, folder); start != path.end()) {
		std::vector<std::string> loop{start, path.end()};
		loop.push_back(folder);
		return loop;
	}
	const auto targets = includes.find(folder);
	if (targets == includes.end() || done.contains(folder)) {
		return {};
	}
	path.push_back(folder);
	for (const auto& [target, where] : targets->second) {
		if (auto loop = LoopFrom(target, includes, path, done); !loop.empty()) {
			return loop;
		}
	}
	path.pop_back();
	done.insert(folder);
	return {};
}

// The first loop as "a includes b (file:line)" lines, or "" for none.
std::string DescribeLoop(const Includes& includes) {
	std::set<std::string> done;
	for (const auto& [folder, targets] : includes) {
		std::vector<std::string> path;
		const auto loop = LoopFrom(folder, includes, path, done);
		if (loop.empty()) {
			continue;
		}
		std::string text;
		for (size_t i = 0; i + 1 < loop.size(); ++i) {
			text += std::format("  {} includes {} ({})\n", loop[i], loop[i + 1], includes.at(loop[i]).at(loop[i + 1]));
		}
		return text;
	}
	return {};
}

TEST(EngineFolders, NoneDependsOnItselfThroughOthers) {
	const Includes includes = ReadEngine(ENGINE_SOURCE_DIR);
	ASSERT_TRUE(includes.contains("render")) << "read no includes from " << ENGINE_SOURCE_DIR;

	EXPECT_EQ(DescribeLoop(includes), "")
		<< "Move what both sides need into the lower folder (docs/architecture.md, \"Folder layers\").";
}

TEST(EngineFolders, ALoopIsNamedByTheIncludesThatCloseIt) {
	const Includes includes{
		{"app", {{"render", "app/app.cpp:1"}}},
		{"render", {{"assets", "render/a.hpp:2"}, {"core", "render/a.hpp:3"}}},
		{"assets", {{"scene", "assets/b.cpp:4"}}},
		{"scene", {{"render", "scene/c.cpp:5"}}},
	};

	EXPECT_EQ(
		DescribeLoop(includes),
		"  render includes assets (render/a.hpp:2)\n"
		"  assets includes scene (assets/b.cpp:4)\n"
		"  scene includes render (scene/c.cpp:5)\n"
	);
}

} // namespace
