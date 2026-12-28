#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <vector>

// Turns shader files into the source a compiler takes, so one file serves every target and every variant. CPU only.
namespace engine::gfx {

// One shader's source, spliced from generated text and files, that remembers where each of its lines came from, so a
// compiler's line number becomes the file and line to fix. Each `#include "file"` line of a file is replaced by that
// file, found relative to the including file; a file already in the source is skipped, so shared code needs no guards.
class ShaderSource {
public:
	// Appends text made in code (a variant's flags, generated declarations), located as `name`:line.
	void AppendText(std::string_view text, std::string_view name);
	// Appends the file at `path` with its includes spliced in; nothing when it is already in. The error names the
	// file that couldn't be read.
	[[nodiscard]] std::expected<void, std::string> AppendFile(const std::filesystem::path& path);

	[[nodiscard]] const std::string& Text() const { return text_; }
	// Where line `line` (from 1) of Text() came from, as "file:line", or "?" for a line the source doesn't have.
	[[nodiscard]] std::string Locate(uint32_t line) const;

private:
	struct Origin {
		uint32_t name{0}; // index into names_
		uint32_t line{0}; // from 1
	};

	void AppendLine(std::string_view line, uint32_t name, uint32_t number);
	uint32_t NameIndex(std::string name);

	std::string text_;
	std::vector<Origin> lines_; // one per line of text_
	std::vector<std::string> names_;
	std::set<std::filesystem::path> files_; // appended so far, normalized
};

} // namespace engine::gfx
