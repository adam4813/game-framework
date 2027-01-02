// The engine's folders form layers: each depends only on those below it. A loop between folders fails here, with the
// includes that close it. Games use the engine through its public headers only, so the rest can move freely.

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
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

// What a game may include: engine.hpp, engine_context.hpp, a folder's index header `<folder>/<folder>.hpp`, and the few
// kept out of engine.hpp because most games need none of them.
constexpr std::array<std::string_view, 4>
	kPublicByName{"app/run_app.hpp", "app/run_headless.hpp", "app/flecs_remote.hpp", "physics/jolt/jolt_module.hpp"};

bool IsPublicHeader(const std::string_view path) {
	const size_t slash = path.find('/');
	return slash == std::string_view::npos
		   || std::ranges::contains(kPublicByName, path)
		   || path.substr(slash + 1) == std::format("{}.hpp", path.substr(0, slash));
}

// The includes of `text` that aren't public, as "file:line includes engine/..." lines.
std::string InternalIncludes(std::istream& text, const std::string_view file) {
	constexpr std::string_view kPrefix = "#include \"engine/";
	std::string found;
	std::string line;
	for (int number = 1; std::getline(text, line); ++number) {
		if (!line.starts_with(kPrefix)) {
			continue;
		}
		const std::string path = line.substr(kPrefix.size(), line.find('"', kPrefix.size()) - kPrefix.size());
		if (!IsPublicHeader(path)) {
			found += std::format("  {}:{} includes engine/{}\n", file, number, path);
		}
	}
	return found;
}

// Calls `visit` with each file under every built game's `folder`, named from the games directory. Returns how many.
int ForEachGameFile(
	const std::string_view folder,
	const std::function<void(std::istream&, const std::string&)>& visit
) {
	int read = 0;
	for (const auto& game : fs::directory_iterator{ENGINE_GAMES_DIR}) {
		const fs::path root = game.path() / folder;
		if (!fs::is_directory(root) || fs::exists(game.path() / "OUT_OF_BUILD.md")) {
			continue;
		}
		for (const auto& entry : fs::recursive_directory_iterator{root}) {
			if (entry.is_regular_file()) {
				std::ifstream text{entry.path()};
				visit(text, entry.path().lexically_relative(ENGINE_GAMES_DIR).generic_string());
				++read;
			}
		}
	}
	return read;
}

// How code reads keys, mouse buttons and mouse movement itself. The pointer's position isn't here: no Action has it.
constexpr std::array<std::string_view, 12> kRawReads{
	"KeyCode::",
	"IsKeyDown(",
	"IsKeyUp(",
	"WasKeyPressed",
	"RawInput",
	".mouse.left",
	".mouse.right",
	".mouse.middle",
	".mouse.scroll",
	".mouse.relative",
	".mouse.raw_relative",
	"GetInputState(", // scripts
};

// Games not on the Action Map yet. Take a file out when it is; add none.
constexpr std::array<std::string_view, 4> kStillRaw{
	"crabnado/src/controls.cpp",
	"crabnado/src/story_comic.cpp",
	"crabnado/src/title_scene.cpp",
	"signal-room/src/room/bindings.cpp",
};

// The lines of `text` that read input raw, as "file:line: <what>" lines.
std::string RawInputReads(std::istream& text, const std::string_view file) {
	std::string found;
	std::string line;
	for (int number = 1; std::getline(text, line); ++number) {
		for (const auto read : kRawReads) {
			if (line.contains(read)) {
				found += std::format("  {}:{}: {}\n", file, number, read);
			}
		}
	}
	return found;
}

TEST(GameInput, GamesReadActions) {
	std::string found;
	const auto check = [&found](std::istream& text, const std::string& file) {
		const bool code = file.ends_with(".hpp") || file.ends_with(".cpp") || file.ends_with(".as");
		if (code && !std::ranges::contains(kStillRaw, file)) {
			found += RawInputReads(text, file);
		}
	};
	ASSERT_GT(ForEachGameFile("src", check), 0) << "read no sources from " << ENGINE_GAMES_DIR;
	ASSERT_GT(ForEachGameFile("assets/scripts", check), 0) << "read no scripts from " << ENGINE_GAMES_DIR;

	EXPECT_EQ(found, "") << "Bind an Action and read it with input::GetAction (src/engine/input/README.md).";
}

TEST(GameInput, ARawReadIsNamedByFileAndLine) {
	std::istringstream text{"int a;\nif (input.IsKeyDown(key)) {}\n"};

	EXPECT_EQ(RawInputReads(text, "farm/a.cpp"), "  farm/a.cpp:2: IsKeyDown(\n");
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

TEST(PublicHeaders, GamesIncludeNothingElse) {
	std::string found;
	const int read = ForEachGameFile("src", [&found](std::istream& text, const std::string& file) {
		if (file.ends_with(".hpp") || file.ends_with(".cpp")) {
			found += InternalIncludes(text, file);
		}
	});

	ASSERT_GT(read, 0) << "read no sources from " << ENGINE_GAMES_DIR;
	EXPECT_EQ(found, "")
		<< "Include the folder's index header, engine/<folder>/<folder>.hpp, and export the type there.";
}

TEST(PublicHeaders, AnInternalOneIsNamedByFileAndLine) {
	std::istringstream text{
		"#include \"engine/engine.hpp\"\n#include \"engine/app/run_app.hpp\"\n#include \"engine/ui/ui.hpp\"\n"
		"#include \"engine/physics/jolt/jolt_backend.hpp\"\n"
	};

	EXPECT_EQ(InternalIncludes(text, "farm/a.cpp"), "  farm/a.cpp:4 includes engine/physics/jolt/jolt_backend.hpp\n");
}

} // namespace
