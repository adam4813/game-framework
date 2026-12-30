#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace engine::scripting {

// Maps to the three built-in Flecs phases used for script dispatch:
//   Pre  → flecs::PreUpdate
//   On   → flecs::OnUpdate
//   Post → flecs::PostUpdate
enum class ScriptTickPhase : uint8_t {
	Pre,
	On,
	Post,
};

// Forward declare so ScriptComponent can hold a pointer without pulling in backend headers.
class IScriptInstance;

// Owns nothing, but keeps a script instance from being shared or leaked by ScriptComponent's value semantics.
//
// Flecs copy- or move-assigns a new ScriptComponent over a live one on `set`, before its OnSet observer runs, so the
// observer can no longer see the old instance. Assigning onto a slot therefore parks the displaced instance as
// `retired`, which the observer tears down. Copying a slot never copies the instance: a copy starts empty, so two
// components never dispatch to, or destroy, one instance.
class ScriptInstanceSlot {
public:
	ScriptInstanceSlot() = default;
	ScriptInstanceSlot(const ScriptInstanceSlot&) noexcept {}
	ScriptInstanceSlot(ScriptInstanceSlot&& other) noexcept :
			current_(std::exchange(other.current_, nullptr)), retired_(std::exchange(other.retired_, nullptr)),
			current_runs_destroy_(std::exchange(other.current_runs_destroy_, false)),
			retired_runs_destroy_(std::exchange(other.retired_runs_destroy_, false)) {}
	ScriptInstanceSlot& operator=(const ScriptInstanceSlot& other) {
		if (this != &other) {
			Retire();
		}
		return *this;
	}
	ScriptInstanceSlot& operator=(ScriptInstanceSlot&& other) noexcept {
		if (this != &other) {
			Retire();
			current_ = std::exchange(other.current_, nullptr);
			current_runs_destroy_ = std::exchange(other.current_runs_destroy_, false);
		}
		return *this;
	}
	~ScriptInstanceSlot() = default;

	[[nodiscard]] IScriptInstance* get() const { return current_; }
	[[nodiscard]] IScriptInstance* operator->() const { return current_; }
	[[nodiscard]] explicit operator bool() const { return current_ != nullptr; }
	[[nodiscard]] bool operator==(std::nullptr_t) const { return current_ == nullptr; }

	void Reset(IScriptInstance* instance) {
		current_ = instance;
		current_runs_destroy_ = false;
	}

	// Whether OnDestroy should run for the current instance: true once OnInit succeeded, false after a throw.
	void SetRunsOnDestroy(const bool runs) { current_runs_destroy_ = runs; }

	// Parks the current instance for the teardown pass (a replace through `modified` has no assignment to do it).
	void Retire() {
		if (current_) {
			retired_ = current_;
			retired_runs_destroy_ = current_runs_destroy_;
		}
		current_ = nullptr;
		current_runs_destroy_ = false;
	}

	// Hands the parked instance to the caller, who destroys it. Null when nothing was displaced.
	struct Retired {
		IScriptInstance* instance{nullptr};
		bool runs_on_destroy{false};
	};
	[[nodiscard]] Retired TakeRetired() {
		return {std::exchange(retired_, nullptr), std::exchange(retired_runs_destroy_, false)};
	}

private:
	IScriptInstance* current_{nullptr};
	IScriptInstance* retired_{nullptr};
	bool current_runs_destroy_{false};
	bool retired_runs_destroy_{false};
};

// Script compilation/execution error state.
enum class ScriptError : uint8_t {
	None,          // No error; script is valid
	LoadFailed,    // File read error
	CompileFailed, // Syntax or compile-time error
	RuntimeError,  // The script threw in OnInit or a Tick; it is not called again
};

// Attached as a component on a *child* entity of the host entity.
// Multiple scripts per entity attach by creating multiple child entities, each with one ScriptComponent.
//
//   auto s = world.entity("FooScript").child_of(host);
//   s.set<ScriptComponent>({ .source_path = "scripts/foo.as" });
//
// The script itself is the component, so its `self` is the host (the child's parent): the entity
// whose components it reads and writes. The child only carries the ScriptComponent.
//
// source_path and inline_source are mutually exclusive:
//   - source_path:   backend reads and compiles the file.
//   - inline_source: raw script text for dynamically generated scripts.
//
// instance is filled by the backend's OnSet observer. Tick systems dispatch
// directly through it — no backend involvement in the hot path. error tracks
// failures during compilation or execution so callers can detect issues; a script with an
// error is never called again.
struct ScriptComponent {
	std::string source_path;   // asset path (core::ResolvePath); empty when using inline source
	std::string inline_source; // raw script text (empty when using a file path)

	ScriptInstanceSlot instance;          // backend-owned; direct dispatch target; never shared by copies
	bool initialized{false};              // true after IScriptInstance::OnInit has been called
	ScriptError error{ScriptError::None}; // compilation or runtime failure; None while the script runs
	std::string error_message;            // human-readable error detail
};

// Relationship tag for component traversal in script Get calls.
//
// When component C has the pair (ScriptTraversal, Rel) added to its component entity, the
// scripting backend's GetC() accessor will also try finding C on the entity that `this` targets
// via Rel whenever C is not found directly on the host entity.
//
// Usage (typically in a module constructor):
//   world.component<assets::Material>()
//       .add<scripting::ScriptTraversal>(world.component<render::RenderWith>());
//
// This lets scripts call self.GetMaterial() on entities that declare their material via a
// RenderWith relationship, rather than having Material set directly on them.
struct ScriptTraversal {};

} // namespace engine::scripting
