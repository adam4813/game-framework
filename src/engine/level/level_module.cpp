#include "level_module.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <flecs.h>
#include <nlohmann/json.hpp>

#include "engine/core/core.hpp"
#include "engine/ecs/ecs.hpp"
#include "level_components.hpp"

namespace engine::level {

namespace {

using json = nlohmann::json;
namespace fs = std::filesystem;

// File References ("@file:path/to/file.json", see core/json_file_ref.hpp) are resolved here as the tree is built,
// in two places:
//   - Entity/child arrays:    "entities": [ "@file:npcs/player.json", { ... } ]
//   - Component values:       "component_name": "@file:data/material.json"
// Bare strings in arrays are reserved for future entity-by-name references and are NOT treated
// as file refs; the sigil is always required to trigger file loading.
constexpr std::string_view kFileRefLogTag = "Level:FileRef";

// Builds entities from a JSON definition tree using the factories registered in LevelRegistry
// (Builder pattern). For each entity it assembles the components, wires the link to its parent (a
// relationship beyond the implicit ChildOf) and recurses into children — so a material can be a
// first-class nested child linked to its renderable via "render_with".
//
// File references are resolved relative to `cur_dir` at each call site. When an entity is loaded
// from a file, its own children resolve relative to *that* file's directory, so entity files are
// self-contained and portable.
class EntityBuilder {
public:
	// `root_file` is the level file being loaded, if any: a reference back to it is a cycle too.
	explicit EntityBuilder(const flecs::world& world, const fs::path& root_file = {}) : world_(world) {
		if (!root_file.empty()) {
			open_files_.push_back(core::FileRefIdentity(root_file));
		}
	}

	// Build an entity from `def` under `parent`. `cur_dir` is used to resolve any "@file:" references.
	// If `def` is an "@file:" string, the referenced file is loaded and built in its own directory.
	flecs::entity Build(const json& def, const flecs::entity parent, const fs::path& cur_dir) {
		if (core::IsFileRef(def)) {
			return BuildFromFile(def.get<std::string>(), parent, cur_dir);
		}

		if (!def.is_object()) {
			ecs::Log(world_).warn("[Level] Entity definition must be an object or \"@file:\" reference — skipping");
			return {};
		}

		// Create anonymously first, then parent, then name. The lookup-free anonymous create avoids a
		// name collision when sibling subtrees under different parents share a child name (e.g. every
		// renderable's material): on a stage the child_of reparent is not yet applied,
		// so a named create (world.entity(name) is lookup-or-create) would resolve the shared name to
		// the same entity and silently merge them. Naming after child_of scopes the name under the
		// parent, keeping each child distinct — and gives levels "instantiate fresh" semantics.
		// Flecs aborts without a message when two siblings share a name, so refuse the second here and say which.
		if (def.contains("name")) {
			const auto& name = def.at("name").get<std::string>();
			if (!sibling_names_.emplace(parent.id(), name).second) {
				ecs::Log(world_).error(
					"[Level] Duplicate entity name '{}' under '{}' — skipping the second",
					name,
					parent ? parent.name().c_str() : "(root)"
				);
				return {};
			}
		}
		const flecs::entity e = world_.entity();
		if (parent) {
			e.child_of(parent);
		}
		if (def.contains("name")) {
			const auto name = def.at("name").get<std::string>();
			e.set_name(name.c_str());
			named_[name] = e; // record for name-based ref resolution (see ResolveRefs)
		}
		if (prefab_) {
			e.add(flecs::Prefab); // before its components, so no observer or system takes it for a live entity
		}
		else if (ecs::IsRegistered<ecs::LevelEntity>(world_)) {
			e.add<ecs::LevelEntity>();
		}
		ApplyComponents(e, def, cur_dir);
		if (parent) {
			ApplyLink(parent, e, def);
		}
		if (def.contains("refs")) {
			for (const auto& [ref, target] : def.at("refs").items()) {
				pending_refs_.push_back({.self = e, .ref = ref, .target = target.get<std::string>()});
			}
		}
		if (def.contains("children")) {
			for (const auto& child : def.at("children")) {
				Build(child, e, cur_dir);
			}
		}
		return e;
	}

	// Build `def` as a prefab called `name` at the root, its children as the prefab's.
	flecs::entity BuildPrefab(json def, const std::string_view name, const fs::path& cur_dir) {
		prefab_ = true;
		def["name"] = name;
		const flecs::entity prefab = Build(def, {}, cur_dir);
		ResolveRefs();
		return prefab;
	}

	// Second pass: wire every "refs" entry now that all named entities exist. Runs after the whole
	// tree is built so an entity can reference a sibling declared later in the file.
	void ResolveRefs() {
		const auto& reg = world_.get<LevelRegistry>();
		for (const auto& [self, ref, target] : pending_refs_) {
			const auto ref_it = reg.refLoaders.find(ref);
			if (ref_it == reg.refLoaders.end()) {
				ecs::Log(world_).warn("[Level] Unknown ref '{}' on entity '{}'", ref, self.name().c_str());
				continue;
			}
			const auto target_it = named_.find(target);
			if (target_it == named_.end()) {
				ecs::Log(world_).warn("[Level] Ref '{}' targets unknown entity '{}'", ref, target);
				continue;
			}
			ref_it->second(self, target_it->second);
		}
	}

	// Applies the "assets" section: each entry's components onto the live Asset its path names.
	void EditAssets(const json& section, const fs::path& cur_dir) const {
		const auto& finder = world_.get<LevelRegistry>().assetFinder;
		if (!finder) {
			ecs::Log(world_).warn("[Level] No module edits Assets; the \"assets\" section is skipped");
			return;
		}
		for (const auto& [path, components] : section.items()) {
			const flecs::entity asset = finder(world_, path);
			if (!asset) {
				ecs::Log(world_).warn(
					"[Level] \"assets\": no live Asset '{}' (is a model that holds it loaded?)",
					path
				);
				continue;
			}
			ApplyComponentObject(asset, components, cur_dir);
		}
	}

private:
	struct PendingRef {
		flecs::entity self;
		std::string ref;
		std::string target;
	};

	// Load an entity definition from a "@file:" reference and build it under `parent`.
	// The loaded file's own directory becomes the base for any nested "@file:" refs inside it.
	flecs::entity BuildFromFile(const std::string& ref, const flecs::entity parent, const fs::path& cur_dir) {
		const auto loaded = core::LoadFileRef(ref, cur_dir, kFileRefLogTag);
		if (!loaded) {
			return {};
		}
		if (std::ranges::find(open_files_, loaded->identity) != open_files_.end()) {
			ecs::Log(world_).error(
				"[{}] File reference cycle: '{}' is already being loaded — skipping the reference",
				kFileRefLogTag,
				loaded->identity.string()
			);
			return {};
		}
		open_files_.push_back(loaded->identity);
		const auto built = Build(loaded->doc, parent, loaded->dir);
		open_files_.pop_back();
		return built;
	}

	void ApplyComponents(const flecs::entity e, const json& def, const fs::path& cur_dir) const {
		if (!def.contains("components")) {
			return;
		}
		ApplyComponentObject(e, def.at("components"), cur_dir);
	}

	void ApplyComponentObject(const flecs::entity e, const json& components, const fs::path& cur_dir) const {
		const auto& reg = world_.get<LevelRegistry>();
		for (const auto& [key, value] : components.items()) {
			const auto it = reg.loaders.find(key);
			if (it == reg.loaders.end()) {
				ecs::Log(world_).warn("[Level] Unknown component '{}' on entity '{}'", key, e.name().c_str());
				continue;
			}
			// A "@file:" string component value loads the JSON from disk and substitutes it.
			if (core::IsFileRef(value)) {
				const auto file_data = core::LoadFileRef(value.get<std::string>(), cur_dir, kFileRefLogTag);
				if (!file_data) {
					continue;
				}
				ApplyComponent(it->second, e, key, file_data->doc);
				continue;
			}
			ApplyComponent(it->second, e, key, value);
		}
	}

	// A loader reading a wrongly typed value (nlohmann throws on `get<int>()` of a string) skips that
	// one component with a warning, rather than aborting the whole level load.
	static void
	ApplyComponent(const ComponentLoader& loader, const flecs::entity e, const std::string& key, const json& value) {
		try {
			loader(e, value);
		}
		catch (const json::exception& ex) {
			ecs::Log(e.world())
				.warn("[Level] Skipping component '{}' on entity '{}': {}", key, e.name().c_str(), ex.what());
		}
	}

	void ApplyLink(const flecs::entity parent, const flecs::entity child, const json& def) const {
		if (!def.contains("link")) {
			return;
		}
		const auto link = def.at("link").get<std::string>();
		const auto& reg = world_.get<LevelRegistry>();
		const auto it = reg.linkLoaders.find(link);
		if (it == reg.linkLoaders.end()) {
			ecs::Log(world_).warn("[Level] Unknown link '{}' on entity '{}'", link, child.name().c_str());
			return;
		}
		it->second(parent, child);
	}

	const flecs::world& world_;
	bool prefab_{false}; // building a prefab rather than a Level's entities
	std::unordered_map<std::string, flecs::entity> named_;
	std::set<std::pair<flecs::entity_t, std::string>> sibling_names_; // (parent id, name) pairs built so far
	std::vector<PendingRef> pending_refs_;
	std::vector<fs::path> open_files_; // entity files being built, outermost first: a reference back to one is a cycle
};

int LoadLevelDocument(
	const flecs::world& world,
	const json& doc,
	const flecs::entity parent,
	const fs::path& base_dir,
	const fs::path& root_file = {}
) {
	if (doc.contains("singletons")) {
		const auto& reg = world.get<LevelRegistry>();
		for (const auto& [key, value] : doc.at("singletons").items()) {
			const auto it = reg.singletonLoaders.find(key);
			if (it == reg.singletonLoaders.end()) {
				ecs::Log(world).warn("[Level] Unknown singleton '{}'", key);
				continue;
			}
			it->second(world, value);
		}
	}

	int count = 0;
	EntityBuilder builder(world, root_file);
	if (doc.contains("entities")) {
		for (const auto& def : doc.at("entities")) {
			builder.Build(def, parent, base_dir);
			++count;
		}
		builder.ResolveRefs();
	}
	// After the entities, so the Assets their components loaded are live.
	if (doc.contains("assets")) {
		builder.EditAssets(doc.at("assets"), base_dir);
	}

	return count;
}

} // namespace

LevelModule::LevelModule(flecs::world& world) {
	world.import<core::CoreModule>(); // the AssetRoot paths resolve against
	world.component<LevelRegistry>();
	world.set<LevelRegistry>({});

	// UseRegistry relationship: pairs a consumer entity with a registry-owning provider.
	// JSON: "refs": { "use_registry": "ProviderEntityName" }
	world.component<UseRegistry>().add(flecs::Traversable);
	RegisterRef(world, "use_registry", [](const flecs::entity self, const flecs::entity target) {
		self.add<UseRegistry>(target);
	});

	// Core can't register a loader for its own component: this module builds on it.
	RegisterComponentLoader(world, "blackboard", [](const flecs::entity e, const json& j) {
		core::Blackboard bb;
		if (j.contains("floats") && j.at("floats").is_object()) {
			for (const auto& [k, v] : j.at("floats").items()) {
				if (v.is_number()) bb.floats[k] = v.get<float>();
			}
		}
		if (j.contains("bools") && j.at("bools").is_object()) {
			for (const auto& [k, v] : j.at("bools").items()) {
				if (v.is_boolean()) bb.bools[k] = v.get<bool>();
			}
		}
		if (j.contains("strings") && j.at("strings").is_object()) {
			for (const auto& [k, v] : j.at("strings").items()) {
				if (v.is_string()) bb.strings[k] = v.get<std::string>();
			}
		}
		e.set<core::Blackboard>(std::move(bb));
	});

	ecs::Log(world).info("[LevelModule] Registered level registry (module factories populate it on import)");
}

void RegisterComponentLoader(const flecs::world& world, const std::string_view name, ComponentLoader loader) {
	if (!ecs::HasSingleton<LevelRegistry>(world)) {
		return;
	}
	world.get_mut<LevelRegistry>().loaders[std::string{name}] = std::move(loader);
}

void RegisterSingletonLoader(const flecs::world& world, const std::string_view name, SingletonLoader loader) {
	if (!ecs::HasSingleton<LevelRegistry>(world)) {
		return;
	}
	world.get_mut<LevelRegistry>().singletonLoaders[std::string{name}] = std::move(loader);
}

void RegisterLink(const flecs::world& world, const std::string_view name, LinkLoader loader) {
	if (!ecs::HasSingleton<LevelRegistry>(world)) {
		return;
	}
	world.get_mut<LevelRegistry>().linkLoaders[std::string{name}] = std::move(loader);
}

void RegisterRef(const flecs::world& world, const std::string_view name, RefLoader loader) {
	if (!ecs::HasSingleton<LevelRegistry>(world)) {
		return;
	}
	world.get_mut<LevelRegistry>().refLoaders[std::string{name}] = std::move(loader);
}

void SetAssetFinder(const flecs::world& world, AssetFinder finder) {
	if (!ecs::HasSingleton<LevelRegistry>(world)) {
		return;
	}
	world.get_mut<LevelRegistry>().assetFinder = std::move(finder);
}

int LoadLevel(const flecs::world& world, const std::string_view path, const flecs::entity parent) {
	if (!ecs::HasSingleton<LevelRegistry>(world)) {
		ecs::Log(world).error("[Level] LevelRegistry not set — import LevelModule before loading a level");
		return -1;
	}

	const std::string file = core::ResolvePath(world.get<core::AssetRoot>(), path);
	const auto doc_opt = core::LoadJsonFile(file, "Level");
	if (!doc_opt) {
		return -1;
	}
	const auto base_dir = fs::path{file}.lexically_normal().parent_path();
	const int count = LoadLevelDocument(world, *doc_opt, parent, base_dir, fs::path{file});
	ecs::Log(world).info("[Level] Loaded '{}' ({} top-level entities)", file, count);
	return count;
}

std::expected<flecs::entity, std::string>
DefinePrefab(const flecs::world& world, const std::string_view name, const std::string_view path) {
	const auto fail = [&world](std::string error) -> std::expected<flecs::entity, std::string> {
		ecs::Log(world).error("[Level] DefinePrefab: {}", error);
		return std::unexpected(std::move(error));
	};
	if (!ecs::HasSingleton<LevelRegistry>(world)) {
		return fail("the level module isn't imported");
	}
	const std::string file = core::ResolvePath(world.get<core::AssetRoot>(), path);
	const auto doc = core::LoadJsonFile(file, "Level");
	if (!doc || !doc->is_object()) {
		return fail(std::format("'{}' isn't an entity definition", file));
	}
	// A module's setup has its own scope, and a prefab belongs at the root, where every build finds it by name.
	flecs::world at = world;
	const flecs::entity scope = at.set_scope(flecs::entity{});
	const std::string prefabName{name};
	flecs::entity prefab;
	const bool taken = static_cast<bool>(world.lookup(prefabName.c_str()));
	if (!taken) {
		EntityBuilder builder(world, fs::path{file});
		prefab = builder.BuildPrefab(*doc, prefabName, fs::path{file}.lexically_normal().parent_path());
	}
	at.set_scope(scope);
	if (taken) {
		return fail(std::format("there is already an entity called '{}'", name));
	}
	return prefab;
}

int LoadLevelFromSource(const flecs::world& world, const std::string_view json_source, const flecs::entity parent) {
	if (!ecs::HasSingleton<LevelRegistry>(world)) {
		ecs::Log(world).error("[Level] LevelRegistry not set — import LevelModule before loading a level");
		return -1;
	}

	json doc;
	try {
		doc = json::parse(json_source);
	}
	catch (const json::parse_error& e) {
		ecs::Log(world).error("[Level] JSON parse error: {}", e.what());
		return -1;
	}

	const int count = LoadLevelDocument(world, doc, parent, fs::current_path());
	ecs::Log(world).info("[Level] Loaded inline level source ({} top-level entities)", count);
	return count;
}

} // namespace engine::level
