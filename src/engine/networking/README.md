# Networking Module

**Experimental.** Gives a world a network role. Its API will change, and it can't host or join yet. Terms are in
[GLOSSARY.md](GLOSSARY.md); why a hosting player shares the Server's world is in
[ADR 0016](../../../docs/adr/0016-one-world-for-the-hosting-player.md).

## Structure

- **networking_components.hpp** — `NetworkRole` and the `NetworkStatus` singleton.
- **networking_module.hpp / .cpp** — `NetworkingModule`.
- **network_role.hpp** — `SetNetworkRole`, internal to the module and its tests.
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
