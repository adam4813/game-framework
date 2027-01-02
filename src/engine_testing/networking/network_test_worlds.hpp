#pragma once

// The public test library for networked games: a Server world and Remote Client worlds in one process, joined in
// memory and stepped on a test clock. It needs no test framework. See README.md.

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "engine/engine.hpp"

namespace engine_testing {

struct NetworkTestSettings {
	// Every world's AssetRoot.
	std::string assetDirectory{"."};
	// Applied to each Remote Client's connection, both ways. Off by default: a frame arrives on the next poll.
	engine::networking::ConditionerSettings network;
	std::uint64_t seed{1};
};

class NetworkTestWorlds {
public:
	// Runs once for every world, with the `networking` module imported: register Messages and join data here, and
	// import the game's modules.
	using Setup = std::function<void(engine::EngineContext&)>;

	// One Frame of the test clock, which is one Tick at the default rate.
	static constexpr std::chrono::microseconds kFrame{1'000'000 / 60};

	// Makes the Server world, playing offline until Host().
	explicit NetworkTestWorlds(Setup setup = {}, NetworkTestSettings settings = {});
	NetworkTestWorlds(const NetworkTestWorlds&) = delete;
	NetworkTestWorlds& operator=(const NetworkTestWorlds&) = delete;
	~NetworkTestWorlds();

	[[nodiscard]] flecs::world& Server() { return *server_->GetWorld(); }

	// Opens the Server to the in-memory Transport, beside whatever `options` holds.
	void Host(engine::networking::HostOptions options = {});

	// Another world, set up as the Server is, that has joined nothing. Join it with Connection().
	flecs::world& AddWorld();

	// A new connecting end to the Server, through the settings' network. Each is good for one Join.
	[[nodiscard]] engine::networking::JoinTarget Connection();

	// A new world that joins the Server. It is a Remote Client once the Welcome arrives, some Frames later.
	flecs::world& AddRemoteClient();

	template<typename T>
	flecs::world& AddRemoteClient(const T& joinData) {
		flecs::world& world = AddWorld();
		engine::networking::Join(world, Connection(), joinData);
		return world;
	}

	// Destroys a world made by AddWorld or AddRemoteClient, which closes its connection.
	void Remove(const flecs::world& world);

	// Destroys the Server world, which closes its connections, as a host quitting does. Only the other worlds may be
	// used afterwards.
	void RemoveServer() {
		server_.reset();
		listener_.reset();
	}

	// Advances the clock a Frame at a time, each time running one Frame of the Server, then of each other world in the
	// order added.
	void Step(int frames = 1);

	// Time passes on the test clock with no world running, as while a Level load blocks every game loop.
	void Elapse(const std::chrono::microseconds time) { now_ += time; }

	// Steps until `done()` holds, checking before each Frame. False if it still doesn't after `maxFrames`.
	[[nodiscard]] bool StepUntil(const std::function<bool()>& done, int maxFrames = 600);

private:
	[[nodiscard]] std::unique_ptr<engine::EngineContext> MakeWorld();

	Setup setup_;
	NetworkTestSettings settings_;
	std::chrono::microseconds now_{0};
	std::uint64_t connections_{0};
	std::shared_ptr<engine::networking::InMemoryTransport> listener_;
	std::unique_ptr<engine::EngineContext> server_;
	std::vector<std::unique_ptr<engine::EngineContext>> others_;
};

} // namespace engine_testing
