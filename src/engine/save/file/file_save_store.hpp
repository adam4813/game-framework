#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/save/save_backend.hpp"

namespace engine::save {

// Where the desktop game keeps its saves: `<exe dir>/saves`. The web has no executable directory, so there it is
// `/saves` in Emscripten's in-memory filesystem, which a page reload clears (the web game saves to localStorage).
[[nodiscard]] std::filesystem::path DefaultSaveDirectory();

// The save backend over files: each slot is `<directory>/<name>.json`. The desktop game's, and a test's or a server's
// over a directory of its own. The directory is created on the first write, so a store that is never written leaves
// nothing on disk.
//
// A write is atomic and durable: the data goes to `<name>.json.tmp`, is flushed to the disk, and is then renamed over
// the slot, so a crash or power loss mid-write leaves the previous save intact. A leftover `.tmp` file is not a slot:
// Read, Has and List ignore it, and the next write to that slot replaces it.
class FileSaveStore final : public ISaveBackend {
public:
	explicit FileSaveStore(std::filesystem::path directory) : directory_(std::move(directory)) {}

	void Write(std::string_view name, std::string_view data) override;
	[[nodiscard]] std::string Read(std::string_view name) const override;
	[[nodiscard]] bool Has(std::string_view name) const override;
	void Delete(std::string_view name) override;
	// Slot names without the extension, sorted.
	[[nodiscard]] std::vector<std::string> List() const override;

	[[nodiscard]] const std::filesystem::path& Directory() const { return directory_; }

private:
	[[nodiscard]] std::filesystem::path SlotPath(std::string_view name) const;

	std::filesystem::path directory_;
};

} // namespace engine::save
