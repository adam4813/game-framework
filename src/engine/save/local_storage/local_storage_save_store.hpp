#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "engine/save/save_backend.hpp"

namespace engine::save {

// The web build's save backend: each slot is a browser localStorage entry, keyed `game_save_<name>`, so slots persist
// across a page reload and don't collide with anything else the page stores. A write is one `setItem`, atomic in the
// browser but with no durability promise beyond what the browser gives. Built only for Emscripten.
class LocalStorageSaveStore final : public ISaveBackend {
public:
	void Write(std::string_view name, std::string_view data) override;
	[[nodiscard]] std::string Read(std::string_view name) const override;
	[[nodiscard]] bool Has(std::string_view name) const override;
	void Delete(std::string_view name) override;
	[[nodiscard]] std::vector<std::string> List() const override;
};

} // namespace engine::save
