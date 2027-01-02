#pragma once

// What the sample Server and a Client of it say to each other, registered by both programs.

#include <functional>

#include "engine/networking/networking.hpp"

namespace sample {

struct Ping {
	int number{0};
};

struct Pong {
	int number{0};
};

// The Server answers each Ping with a Pong of the same number. `onPong` is what a Client does with one.
inline void RegisterPlayMessages(const flecs::world& world, std::function<void(int number)> onPong = {}) {
	world.component<Ping>().member(&Ping::number, "number");
	world.component<Pong>().member(&Pong::number, "number");
	(void) engine::networking::RegisterMessage<Ping>(
		world,
		{.onServer = [](const flecs::world&, const flecs::entity client, const Ping& ping, const auto&) {
			engine::networking::SendToClient(client, Pong{ping.number});
		}}
	);
	engine::networking::MessageHandlers<Pong> handlers;
	if (onPong) {
		handlers.onClient = [onPong = std::move(onPong)](const flecs::world&, const Pong& pong, const auto&) {
			onPong(pong.number);
		};
	}
	(void) engine::networking::RegisterMessage<Pong>(world, std::move(handlers));
}

} // namespace sample
