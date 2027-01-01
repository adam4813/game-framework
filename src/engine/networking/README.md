# Networking Module

**Experimental.** Gives a world a network role and typed Messages, and has the Transports that will carry them. Its API
will change, and it can't host or join yet. Terms are in [GLOSSARY.md](GLOSSARY.md); why a hosting player shares the Server's world is in
[ADR 0016](../../../docs/adr/0016-one-world-for-the-hosting-player.md), and why there are two network Transports in
[ADR 0017](../../../docs/adr/0017-two-network-transports.md).

## Structure

- **networking_components.hpp** — `NetworkRole`, the `NetworkStatus` and `NetworkSettings` singletons, the `Client`
  and `LocalClient` tags, and `NetworkId`.
- **messages.hpp / .cpp** — `RegisterMessage`, the three send calls, and the systems that run handlers.
- **message_registry.hpp** — The registry, the queue and one Message's bytes, internal to the module and its tests.
- **value_codec.hpp**, **value_walk.hpp / .cpp**, **binary_codec.cpp**, **json_codec.cpp** — Reflected values to bytes
  and back, internal to the module.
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

The module's own systems are `CreateLocalClient` (`ServerOnly`, once per Frame) and `DeliverMessages` (every role, at the
start of each Tick: `ecs::TickStart`).

## Clients

Each Client is an entity in the Server's world, with the `Client` tag. The player of the Server's own world is the
**Local Client**, which also has `LocalClient`. It is created at the start of the first Frame. A Dedicated Server turns
it off during setup, and then no observer ever sees one:

```cpp
world.get_mut<engine::networking::NetworkSettings>().localClient = false;
```

## Messages

A Message is a reflected struct, handled by type. Register it once, the same way in every role, before anything is
sent. A module constructor is the place.

```cpp
namespace networking = engine::networking;

struct Chat {
	std::string text;
};

world.component<Chat>().member(&Chat::text, "text");
networking::RegisterMessage<Chat>(world, {
	// A Client sent it to the Server.
	.onServer = [](const flecs::world& world, flecs::entity client, const Chat& chat,
	               const networking::MessageTarget&) { networking::SendToAll(world, chat); },
	// The Server sent it to this Client.
	.onClient = [](const flecs::world& world, const Chat& chat, const networking::MessageTarget&) { Show(world, chat); },
});

networking::SendToServer(world, Chat{"hello"});          // a Command
networking::SendToClient(client, Chat{"only you"});      // from the Server
networking::SendToAll(world, Chat{"everyone"});          // from the Server
```

- **The Local Client** sends and receives with no Transport and no encoding, through the same queue. A hosting or
  offline player needs no special case.
- **When handlers run**: at the start of a Tick, before the simulation, in the order the Messages were received, on the
  main thread. What a handler sends waits for the next Tick. A handler may switch Scene: the new one's simulation runs
  in that same Tick. None runs while an offline game is paused; the Messages wait.
- **What a handler may do**: spawn, change, destroy and send through the `world` and entities it is given, as a system
  does. The changes apply when it returns, so the next handler sees them.
- **Handlers live as long as the world**, so they must not hold anything a Scene unloads. There is one registration per
  type.
- **Targets**: a send takes an optional entity, which the handler gets as `target.entity`. A Message whose target is
  destroyed before delivery is dropped. Naming a target across the network needs replication, which isn't built.
- **Dropped with a log line**: a send in the wrong role, a send to the Server with the Local Client off, and, for now,
  any send from a Remote Client.

### What a Message can hold

`bool`, integers, `float`, `double`, reflected enums, `std::string`, reflected structs (`glm` vectors and quaternions
included), fixed arrays, and the containers registered with `ecs::RegisterVector`, `RegisterDeque` and `RegisterList`.
A struct with no data is a Message too.

`RegisterMessage` returns an error, and logs it, naming a field that can't be sent: a type without reflection,
`flecs::entity`, a set or a map, a bitmask, or a `char*`.

- **Only reflected members cross the network.** A member left out arrives with its default. The Local Client gets the
  whole struct, so a forgotten `.member` shows only for Remote Clients.
- **An enum value needs a constant.** One without can't be encoded.
- **Text can't hold a NUL character.** A `std::string` with one can't be encoded.
- **Prefer a vector for long lists.** Decoding a `std::list` walks to each element.

### Encodings

Both walk the reflection, so a game writes no serialization code.

- **Binary**: little-endian, a fixed width per primitive (pointer-sized integers as 64 bits), and a 32-bit length
  before each string and list. Nothing depends on struct sizes or offsets, so wasm32 and 64-bit builds agree.
- **JSON**, for reading by people: field names, enums by name, and `"NaN"` or `"Infinity"` for those floats.

Decoding never throws. Input that is cut short, has bytes left over, names an unknown or missing field, or claims more
than it holds is an error. A Message's id on the wire is its place among the registered type names, sorted, so it
doesn't depend on registration order; two builds must register the same types.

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
