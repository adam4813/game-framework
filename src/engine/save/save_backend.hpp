#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <flecs.h>

namespace engine::save {

// Where save slots live: a key-value blob store keyed by slot name. Games never call it; they call the save::
// functions (save_slots.hpp), which check the name first, so a backend only ever sees a valid one (IsValidSaveName).
//
// This base class is the null adapter: writes are dropped and every slot reads as missing. The save module installs
// it when no backend was set before import, so a headless world saves nowhere without any setup. The adapters are
// FileSaveStore (save/file/, desktop) and LocalStorageSaveStore (save/local_storage/, the web); RunApp picks one.
class ISaveBackend {
public:
	ISaveBackend() = default;
	ISaveBackend(const ISaveBackend&) = delete;
	ISaveBackend& operator=(const ISaveBackend&) = delete;
	ISaveBackend(ISaveBackend&&) = delete;
	ISaveBackend& operator=(ISaveBackend&&) = delete;
	virtual ~ISaveBackend() = default;

	// Whether the slot now holds `data`. A backend that fails logs why and keeps what the slot held before.
	virtual bool Write(std::string_view /*name*/, std::string_view /*data*/) { return false; }
	// The slot's contents, or "" for a missing slot.
	[[nodiscard]] virtual std::string Read(std::string_view /*name*/) const { return {}; }
	[[nodiscard]] virtual bool Has(std::string_view /*name*/) const { return false; }
	virtual void Delete(std::string_view /*name*/) {}
	// Every slot's name, sorted.
	[[nodiscard]] virtual std::vector<std::string> List() const { return {}; }
};

// Singleton: the world's save backend. Never null once the save module is imported.
struct SaveBackendSingleton {
	std::unique_ptr<ISaveBackend> backend;
};

// True for a slot name that can't escape a save directory: not empty, no path separators, no "..".
[[nodiscard]] bool IsValidSaveName(std::string_view name);

// Makes `backend` the world's save backend, replacing any other. Call it before importing the save module (RunApp
// does, before a game's setup) or after; a test calls it to keep its saves in a temporary directory. A null `backend`
// installs the null adapter.
void SetBackend(const flecs::world& world, std::unique_ptr<ISaveBackend> backend);

} // namespace engine::save
