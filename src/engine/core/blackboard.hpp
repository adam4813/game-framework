#pragma once

#include <string>
#include <unordered_map>
#include <utility>

namespace engine::core {

/// A key-value store on an entity, shared by whatever reads and writes it: a behavior tree's actions and conditions, a
/// widget bound to a key (ui::BindToBlackboard), a script. The parts need not know each other's component types.
struct Blackboard {
	std::unordered_map<std::string, float> floats;
	std::unordered_map<std::string, bool> bools;
	std::unordered_map<std::string, std::string> strings;

	// Convenience helpers.
	void SetFloat(const std::string& key, const float v) { floats[key] = v; }
	void SetBool(const std::string& key, const bool v) { bools[key] = v; }
	void SetString(const std::string& key, std::string v) { strings[key] = std::move(v); }

	[[nodiscard]] float GetFloat(const std::string& key, const float def = 0.0F) const;
	[[nodiscard]] bool GetBool(const std::string& key, const bool def = false) const;
	[[nodiscard]] std::string GetString(const std::string& key, const std::string& def = {}) const;
};

inline float Blackboard::GetFloat(const std::string& key, const float def) const {
	const auto it = floats.find(key);
	return it != floats.end() ? it->second : def;
}
inline bool Blackboard::GetBool(const std::string& key, const bool def) const {
	const auto it = bools.find(key);
	return it != bools.end() ? it->second : def;
}
inline std::string Blackboard::GetString(const std::string& key, const std::string& def) const {
	const auto it = strings.find(key);
	return it != strings.end() ? it->second : def;
}

} // namespace engine::core
