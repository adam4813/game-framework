# Networking Module

**Experimental.** Gives a world a network role, and carries Messages over a Transport. Its API will change, and it
can't host or join yet. Terms are in [GLOSSARY.md](GLOSSARY.md); why a hosting player shares the Server's world is in
[ADR 0016](../../../docs/adr/0016-one-world-for-the-hosting-player.md), and why there are two network Transports in
[ADR 0017](../../../docs/adr/0017-two-network-transports.md).

## Structure

- **networking_components.hpp** — `NetworkRole` and the `NetworkStatus` singleton.
- **networking_module.hpp / .cpp** — `NetworkingModule`.
- **network_role.hpp** — `SetNetworkRole`, internal to the module and its tests.
- **transport.hpp / .cpp** — `ITransport`, its events, `Lane` and `ConnectionId`.
- **in_memory_transport.hpp / .cpp** — `InMemoryTransport`, within one process.
- **network_conditioner.hpp / .cpp** — `NetworkConditioner`.
- **networking.hpp** — Public index header.

## Usage

The module is optional; a game that doesn't import it pays nothing.

```cpp
ctx.GetModuleRegistry().Import(world, "networking"); // the world is now a private Server
const auto& status = world.get<engine::networking::NetworkStatus>(); // read it, never write it
```

## Which systems run where

Tag a system with its role. The tags are in `engine/ecs` (`role_tags.hpp`), so a module or a game uses them without
depending on this one.

```cpp
world.system<Velocity, Position>("Move").kind(flecs::OnUpdate).each(Move)
	.add<engine::ecs::FixedStep>()
	.add<engine::ecs::ServerOnly>();
```

| System tag | Server | Remote Client | Frozen Remote Client |
|---|---|---|---|
| neither | runs | runs | runs |
| `ecs::ServerOnly` | runs | — | — |
| `ecs::RemoteClientOnly` | — | runs | — |

A system with both tags runs nowhere. Without the module a world is a Server. A role change switches the systems of the
running Scene in place, in the Frame, fixed-step and Frame sample pipelines.

**Observers aren't in a pipeline**, so the tags don't gate them. One that depends on the role checks it:

```cpp
world.observer<Health>().event(flecs::OnSet).each([](flecs::entity e, Health& health) {
	if (e.world().get<engine::ecs::RunningRole>() != engine::ecs::RunningRole::Server) {
		return; // a Remote Client only shows what the Server decided
	}
	// ...
});
```

`ecs::RunningRole` is there in every world, with this module or without. Only an observer that needs to tell a frozen
Remote Client's role apart reads `NetworkStatus`.

The module registers no systems of its own.

## Transports

A Transport (`ITransport`) is one end of a link: it connects or accepts, sends whole Messages on two Lanes, and returns
what happened from `Poll()`. `Connect` returns at once; `Connected` or `Disconnected` follows. Ask
`LargestMessage(connection, lane)` before sending, since each Transport and connection has its own limit.
`transport.hpp` states the promises. The module doesn't drive Transports yet.

`InMemoryTransport` is one listening end that any number of connecting ends join:

```cpp
engine::networking::InMemoryTransport server;
auto client = server.MakeConnectingEnd();
client->Connect("memory"); // Connected and Accepted come from the next Poll() of each end
```

`NetworkConditioner` wraps any Transport to add lag, jitter and loss to what that end sends and receives. The caller
supplies its clock and seed, so a run repeats on every platform:

```cpp
std::chrono::microseconds now{0}; // step it between polls
engine::networking::NetworkConditioner slow(
	server.MakeConnectingEnd(),
	{.lag = std::chrono::milliseconds{100}, .jitter = std::chrono::milliseconds{20}, .lossPercent = 5.0F},
	[&now] { return now; },
	seed
);
```

A new Transport passes the shared checks before it is used. Give `tests/support/transport_contract.hpp` a
`checks::TransportFixture` that makes its ends, and add it:

```cpp
ADD_TO_TRANSPORT_CONTRACT(MyTransport, MyFixture);
```

The checks themselves (`tests/support/transport_checks.hpp`) need no gtest and never block, so a browser page can run
them one wait at a time.
