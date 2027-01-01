#include "network_test_worlds.hpp"

namespace engine_testing {

namespace networking = engine::networking;

NetworkTestWorlds::NetworkTestWorlds(Setup setup, NetworkTestSettings settings) :
		setup_(std::move(setup)), settings_(std::move(settings)),
		listener_(std::make_shared<networking::InMemoryTransport>()), server_(MakeWorld()) {}

NetworkTestWorlds::~NetworkTestWorlds() = default;

std::unique_ptr<engine::EngineContext> NetworkTestWorlds::MakeWorld() {
	auto context =
		std::make_unique<engine::EngineContext>(std::make_unique<engine::window::IWindow>(settings_.assetDirectory));
	flecs::world& world = *context->GetWorld();
	context->GetModuleRegistry().Import(world, "networking");
	world.set<networking::NetworkClock>({.now = [this] { return now_; }});
	if (setup_) {
		setup_(*context);
	}
	return context;
}

void NetworkTestWorlds::Host(networking::HostOptions options) {
	options.transports.push_back(listener_);
	networking::Host(Server(), std::move(options));
}

flecs::world& NetworkTestWorlds::AddWorld() {
	others_.push_back(MakeWorld());
	return *others_.back()->GetWorld();
}

networking::JoinTarget NetworkTestWorlds::Connection() {
	return {std::make_shared<networking::NetworkConditioner>(
		listener_->MakeConnectingEnd(),
		settings_.network,
		[this] { return now_; },
		settings_.seed + connections_++
	)};
}

flecs::world& NetworkTestWorlds::AddRemoteClient() {
	flecs::world& world = AddWorld();
	networking::Join(world, Connection());
	return world;
}

void NetworkTestWorlds::Remove(const flecs::world& world) {
	std::erase_if(others_, [&world](const auto& context) { return context->GetWorld()->c_ptr() == world.c_ptr(); });
}

void NetworkTestWorlds::Step(const int frames) {
	const float dt = std::chrono::duration<float>(kFrame).count();
	for (int frame = 0; frame < frames; ++frame) {
		now_ += kFrame;
		if (server_) {
			engine::fixed_step::RunFrame(Server(), dt);
		}
		// By index: a game may add a world from inside a Frame.
		for (std::size_t i = 0; i < others_.size(); ++i) {
			engine::fixed_step::RunFrame(*others_[i]->GetWorld(), dt);
		}
	}
}

bool NetworkTestWorlds::StepUntil(const std::function<bool()>& done, const int maxFrames) {
	for (int frame = 0; frame < maxFrames; ++frame) {
		if (done()) {
			return true;
		}
		Step();
	}
	return done();
}

} // namespace engine_testing
