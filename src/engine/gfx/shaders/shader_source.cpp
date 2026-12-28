#include "shader_source.hpp"

#include <algorithm>
#include <fstream>
#include <optional>

namespace engine::gfx {

namespace {

// The quoted file name of an `#include "file"` line, or nothing for any other line.
std::optional<std::string> IncludedFile(const std::string& line) {
	constexpr std::string_view kDirective = "#include";
	const std::size_t start = line.find_first_not_of(" \t");
	if (start == std::string::npos || !std::string_view{line}.substr(start).starts_with(kDirective))
		return std::nullopt;
	const std::size_t open = line.find('"', start + kDirective.size());
	if (open == std::string::npos) return std::nullopt;
	const std::size_t close = line.find('"', open + 1);
	if (close == std::string::npos) return std::nullopt;
	return line.substr(open + 1, close - open - 1);
}

} // namespace

void ShaderSource::AppendLine(const std::string_view line, const uint32_t name, const uint32_t number) {
	text_ += line;
	text_ += '\n';
	lines_.push_back({.name = name, .line = number});
}

uint32_t ShaderSource::NameIndex(std::string name) {
	const auto it = std::ranges::find(names_, name);
	if (it != names_.end()) return static_cast<uint32_t>(it - names_.begin());
	names_.push_back(std::move(name));
	return static_cast<uint32_t>(names_.size() - 1);
}

void ShaderSource::AppendText(const std::string_view text, const std::string_view name) {
	const uint32_t index = NameIndex(std::string{name});
	uint32_t number = 0;
	std::size_t start = 0;
	while (start < text.size()) {
		std::size_t end = text.find('\n', start);
		if (end == std::string_view::npos) end = text.size();
		std::string_view line = text.substr(start, end - start);
		if (line.ends_with('\r')) line.remove_suffix(1);
		AppendLine(line, index, ++number);
		start = end + 1;
	}
}

std::expected<void, std::string> ShaderSource::AppendFile(const std::filesystem::path& path) {
	if (!files_.insert(path.lexically_normal()).second) return {};
	std::ifstream file{path};
	if (!file) return std::unexpected("cannot read shader file '" + path.generic_string() + "'");
	const uint32_t index = NameIndex(path.generic_string());
	uint32_t number = 0;
	for (std::string line; std::getline(file, line);) {
		++number;
		if (line.ends_with('\r')) line.pop_back();
		if (const auto included = IncludedFile(line)) {
			if (auto spliced = AppendFile(path.parent_path() / *included); !spliced) return spliced;
			continue;
		}
		AppendLine(line, index, number);
	}
	return {};
}

std::string ShaderSource::Locate(const uint32_t line) const {
	if (line == 0 || line > lines_.size()) return "?";
	const Origin& origin = lines_[line - 1];
	return names_[origin.name] + ":" + std::to_string(origin.line);
}

std::expected<std::string, std::string>
LoadShaderSource(const std::filesystem::path& path, const std::string_view header) {
	ShaderSource source;
	if (auto loaded = source.AppendFile(path); !loaded) return std::unexpected(std::move(loaded).error());
	if (source.Text().starts_with("#version")) return source.Text();
	return std::string{header} + source.Text();
}

} // namespace engine::gfx
