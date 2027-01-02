# Networking Module

**Experimental.** Gives a world a network role, lets others join it, carries typed Messages between them and
replicates entities with their movement and marked components. Its API will change. It has an in-memory Transport and, for desktop, a
[GameNetworkingSockets](#joining-by-host-and-port-gamenetworkingsockets) one and a [WebRTC](#webrtc-given-signaling)
one. Terms are in
[GLOSSARY.md](GLOSSARY.md); why a hosting player shares the Server's world is in
[ADR 0016](../../../docs/adr/0016-one-world-for-the-hosting-player.md), and why there are two network Transports in
[ADR 0017](../../../docs/adr/0017-two-network-transports.md).

## Structure

- **networking_components.hpp** — `NetworkRole`, the `NetworkStatus` and `NetworkSettings` singletons, the `Client`
  and `LocalClient` tags, the `Controls` relationship, `NetworkId`, and `Replicated`, `NoMovementReplication` and
  `NetworkIdentity`.
- **session.hpp / .cpp** — `Host`, `Join`, `Leave`, `Kick`, join data, Transport adapters, `NetworkClock`, the systems
  that receive and send, and what happens when the program stops.
- **session_state.hpp**, **handshake.hpp / .cpp**, **fingerprint.hpp** — Connections, the join request's and Welcome's
  format and the build fingerprint, internal to the module.
- **messages.hpp / .cpp** — `RegisterMessage`, the three send calls, and the systems that run handlers.
- **replication.hpp / .cpp**, **replication_state.hpp** — Network Ids, spawns, destroys, Latest state, confirmations
  and what each side remembers, internal to the module.
- **latest_state.hpp / .cpp** — An entity's state as a list of binary parts: deltas and their wire form.
- **movement.hpp / .cpp** — Movement, the first two parts: an entity's parent with its pose under it, and its scale.
- **ordered.hpp / .cpp** — Ordered components: finding each Tick's changes and applying them in turn, internal to the
  module.
- **split.hpp / .cpp** — A reliable frame too large for one Message, in pieces and together again, internal to the
  module.
- **replicated_components.hpp** — `RegisterReplicated` and `SetReplicationFilter`.
- **visibility.hpp / .cpp** — What each Client may be sent and owns, internal to the module.
- **component_parts.hpp / .cpp** — The marked types as parts: capturing and writing them, internal to the module.
- **message_registry.hpp** — The registry, the queue and one Message's bytes, internal to the module and its tests.
- **value_codec.hpp**, **value_walk.hpp / .cpp**, **binary_codec.cpp**, **json_codec.cpp** — Reflected values to bytes
  and back, internal to the module.
- **networking_module.hpp / .cpp** — `NetworkingModule`.
- **network_role.hpp** — `SetNetworkRole`, internal to the module and its tests.
- **transport.hpp / .cpp** — `ITransport`, its events, `Lane` and `ConnectionId`.
- **in_memory_transport.hpp / .cpp** — `InMemoryTransport`, within one process.
- **network_conditioner.hpp / .cpp** — `NetworkConditioner`.
- **pacing.hpp / .cpp** — The reliable frames waiting for each Client and the window that lets them go, internal to the
  module.
- **networking.hpp** — Public index header.
- **gns/** — The GameNetworkingSockets adapter, a library of its own (`gns/gns_transport.hpp`, not in the index header).
  A folder under `networking/` is a Transport adapter and stays out of `engine_lib`.
- **webrtc/** — The WebRTC adapter, likewise (`webrtc/webrtc_transport.hpp`, `webrtc/signaling.hpp`). `peer.hpp` is
  what it needs from a platform, and `rtc_peer.cpp` is that on `libdatachannel`.

## Usage

The module is optional; a game that doesn't import it pays nothing.

```cpp
ctx.GetModuleRegistry().Import(world, "networking"); // the world is now a private Server
const auto& status = world.get<engine::networking::NetworkStatus>(); // read it, never write it
```

Import it before the first Scene or Level loads: only then are their entities tagged as part of the Level
(`ecs::LevelEntity`), which decides what stays when a Client leaves.

## Sessions

```cpp
struct PlayerInfo {
	std::string name;
};

// In every role, before a Host or Join (a module constructor is the place).
world.component<PlayerInfo>().member(&PlayerInfo::name, "name");
networking::RegisterJoinData<PlayerInfo>(
	world,
	[](const flecs::world&, const PlayerInfo& info, const std::optional<std::string>&) -> std::expected<void, std::string> {
		return info.name.empty() ? std::unexpected("pick a name") : std::expected<void, std::string>{};
	}
);

// The Server.
LoadArena(world);
networking::AnnounceLevel(world, "Arena"); // the Level joiners load
networking::Host(world, {.maxClients = 8});

// A joiner.
networking::Join(world, address, PlayerInfo{"ann"});
```

- **Calls** take effect at the start of the next Frame, so UI code can make them. `Host` or `Join` while hosting,
  joining or joined logs an error and changes nothing.
- **Hosting** opens the running world in place. Its player goes on as the Local Client.
- **Joining**: the joiner stays a private Server, still playing, until the Welcome. `NetworkStatus::progress` goes
  `Connecting`, `Joining`, `Joined`. A failure sets `failure` and `failureText` and changes nothing else. A join gives
  up after 20 seconds of `NetworkClock` time.
- **The Server's checks**, in order: the build fingerprint, the game's accept function, the Client limit. The function
  may destroy another Client entity to free its seat.
- **At the Welcome** the Local Client is removed (save in an `OnRemove` observer, while the world is still whole), the
  world becomes a Remote Client, then the status says `Joined`. The Server's Tick rate applies.
- **Level**: the Server calls `AnnounceLevel(world, name)` once its own world has the Level up and the one before gone,
  on every change, a reload included, hosting or not. A Client reads `NetworkStatus::level` and `levelNumber` as it
  begins loading, loads it its own way, then calls `ReportLevelReady(world, levelNumber)`. A report for an announcement
  the Server has since replaced is ignored.
- **Client entities**: the joiner's data is on it as your component before the `Client` tag is added, so an observer of
  `Client` can read it and send to it. Say which entity it controls with `client.add<networking::Controls>(entity)`.
  Destroying a Client entity disconnects it. A Client that leaves has its entity destroyed.
- **Pause**: while hosting or joined, Ticks run through a pause (`FixedStepConfig::run_while_paused`), so simulation
  belongs on the Tick. The game's setting comes back afterwards.

### Ending a Session

```cpp
networking::Leave(world);                  // a Remote Client leaves; a hosting Server closes to others
networking::Kick(client, "no swearing");   // on the Server
```

Every ending has a kind (`NetworkFailure`) and a text.

| Kind | What happened |
|---|---|
| `Left` | The Client called `Leave` or stopped its program. |
| `Kicked` | `Kick`, or the game destroyed the Client entity. |
| `ServerClosed` | The Server called `Leave` or stopped its program. |
| `Silent` | The connection was lost, or nothing arrived for `NetworkSettings::silenceSeconds` (10). |
| `BadMessage` | One side sent something the other couldn't decode. |

A failed `Join` has one of these. `NetworkStatus::failureCode` also holds the signaling service's own error code,
when it was the one that refused, so a game can word `rate_limited` apart.

| Kind | What happened |
|---|---|
| `Refused` | The Server turned the joiner away; the text is its reason. |
| `ServerNotResponding` | No answer from the Server. |
| `NoRoute` | No way to the Server: a name that can't be found, or no route between the two ends. |
| `CodeNotFound` | No Server has that Join Code. |
| `ServiceUnreachable` | The signaling service couldn't be reached, or wouldn't serve this game or this address. |
| `OutdatedGame` | The signaling service speaks another version than this build. |
| `BadMessage` | The Server's answer doesn't decode. |

A Transport says which through `Disconnected::kind` (`DisconnectKind` in `transport.hpp`).

- **On a Remote Client**, `NetworkStatus::failure` and `failureText` say why. Unless it left, the world stays a
  **frozen** Remote Client: the last picture stays, and neither `ServerOnly` nor `RemoteClientOnly` systems run, until
  `Leave` or a new `Join`. A failed `Join` from there leaves it frozen.
- **`Leave`** makes the world a private Server with a new Local Client. It is safe to call in any state, and cancels a
  join in progress. Unload your own Level, in the same place: playing on in one kept loaded isn't promised.
- **On the Server**, observe the removal of the `Client` tag. The entity is still whole: its join data,
  `SessionEnd{kind, text}` and what it `Controls`. Afterwards the controlled entity is destroyed, unless it is part of
  the Level (`ecs::LevelEntity`: placed by `level::LoadLevel` or a Scene's `Load`). Keep a spawned body by clearing the
  link in the observer: `client.remove<networking::Controls>(flecs::Wildcard)`.
- **A body spawned inside a Scene's `Load`** and linked with `Controls` there isn't part of the Level: networking takes
  the tag off an entity a Client already controls, so it goes when they leave. A level file's entities are tagged as
  they are made, before any link, so they stay.
- **Use `Kick`, not `destruct`**, to end a Session: a game that destroys a Client entity itself keeps its body.
- **The same observer runs as the world is destroyed**, for every Client still there, the Local Client included.
- **Silence**: `NetworkStatus::serverSilenceSeconds` grows while the Server isn't heard, so a game can warn early. It is
  written every Frame without an `OnSet`. Time in which a world wasn't running Frames, such as during a Level load,
  isn't counted. A Transport that hears its peer's machine below the game loop (`SilentFor`) also covers the peer's
  load; with one that can't, a load longer than the limit ends the Session.
- **Rejoining is a new Session** with a new Client entity. To hand someone their old seat back, `Kick` their old Client
  in the accept function, which runs before the limit is checked. Recognize them by a random token the game stores: a
  name can be impersonated.
- **Changing Level**: call `AnnounceLevel` again. Each Remote Client's `NetworkStatus::level` and `levelNumber` change,
  ahead of any Message sent after the call, and the Network Ids come off the old Level's entities. Unload it, load the
  new one and report it with `ReportLevelReady`.
- **Stopping the program** (`RunApp` and `RunHeadless`): no more joiners are taken, everyone is told goodbye, the save
  function runs with every Client and body still there, and the program waits up to 2 seconds for the goodbyes. A
  closing browser tab sends nothing, so the others notice by silence.

### The build fingerprint

A join is refused unless both builds agree on the protocol version, every Message type's name and reflected fields
(names, kinds, nesting, enum constants), every replicated component type likewise with its delivery and whether it has
delta functions, the names of the `Replicated` prefabs, the join data type's fields and
`NetworkSettings::version`. Set the version
text to cover what the engine can't see, such as an edited Level or script. Message type names differ between compilers
for a type in an anonymous namespace, so register plain named structs.

### Transport adapters

An address picks the adapter that takes it. Register each once at startup:

```cpp
networking::RegisterTransportAdapter(world, {.takes = IsMyAddress, .connect = MakeMyEnd, .listen = MakeMyListener});
```

`connect` and `listen` are given the `NetworkSettings`, whose silence setting the adapter must keep to.
`HostOptions::transports` and a `JoinTarget` holding an `ITransport` skip the adapters, as tests do. The
[test library](../../engine_testing/networking/README.md) runs a Server and Remote Clients in one process.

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

The module's own systems are `CreateLocalClient` (`ServerOnly`, once per Frame), `NetworkReceive` (once per Frame,
before the Ticks), `NetworkSend` (`PostFrame`) and `DeliverMessages` (every role, at the start of each Tick:
`ecs::TickStart`).

## Clients

Each Client is an entity in the Server's world, with the `Client` tag. The player of the Server's own world is the
**Local Client**, which also has `LocalClient`. It is created at the start of the first Frame. A Dedicated Server turns
it off during setup, and then no observer ever sees one:

```cpp
world.get_mut<engine::networking::NetworkSettings>().localClient = false;
```

## Replication

Tag an entity `networking::Replicated` and it exists on every Remote Client, moves there and goes when it is destroyed
here. Nothing else is needed on either side but the same prefab or Level.

```cpp
// In every role, at startup, before Host or Join (a module constructor is the place).
world.prefab("Crate")
	.add<networking::Replicated>()
	.set<spatial::Transform>({})
	.set<physics::CollisionShape>({})
	.set<physics::RigidBody>({});

// Which components cross, in every role too.
world.component<Health>().member(&Health::value, "value");
networking::RegisterReplicated<Health>(world);

// On the Server only.
world.entity().is_a(world.lookup("Crate")).set<spatial::Transform>({.position = {0.0F, 4.0F, 0.0F}}).set<Health>({5});
```

- **Prefabs**: an entity spawned during play must be an instance (`is_a`) of a named prefab. Each Client instantiates its
  own, which may have parts the Server's lacks, such as a mesh. Define one in C++, or from a level JSON file with
  `level::DefinePrefab`. An entity with no such prefab, outside a Level, logs an error and stays on the Server.
- **Put `Replicated` on the prefab** where possible, and **define replicated prefabs in a module's setup**, in every
  role, before any join, not in a Scene's `Load`. The fingerprint holds the path of each prefab carrying the tag, so a
  build missing one is refused. Other prefabs may differ between builds. An entity tagged itself, from an untagged
  prefab, replicates too, but nothing is checked at the join: a Client with no prefab of that name ends its Session
  with `BadMessage`, naming it, when the spawn arrives.
- **Level entities** (`ecs::LevelEntity`), and the children a prefab brings, aren't spawned: each Client has its own,
  and binds it by name path (a child's from its spawned root). In level JSON, `"replicated": {}` opts an entity in, and
  `{"movement": false}` leaves its movement to the game.
  - A step of the path with no name logs an error, and the entity stays out. A path a Client can't find is logged there
    and ignored, so a Server may have details of its own.
  - One destroyed on the Server is destroyed on Clients, later joiners included.
  - One destroyed and made again under the same name is bound again, under a new Network Id. A Client keeps its entity
    when both happen within a Frame. Later than that it has destroyed its own and can't make another: it logs that there
    is nothing to bind, once. Spawn what must come and go from a prefab outside the Level.
  - Disabling one, or taking `Replicated` off, stops its updates: Clients forget its Network Id and keep the entity as
    it was. Enabled or tagged again, it is bound again as it is then. Destroyed while disabled or untagged, it stays on
    the Clients that have it.
- **Disabling a spawned entity**, or taking `Replicated` off it, destroys it on Clients. The children its prefab brought
  go with it, and all are spawned again, under new Network Ids, when it is back.
- **Level first**: a Client is sent nothing until it calls `ReportLevelReady`, a game without Levels included (report
  `NetworkStatus::level`, which is then empty).
- **Network Ids**: each replicated entity carries `NetworkIdentity{id}` on the Server and on every Client, once the
  Server is hosting. An id is never used again in that Server's run.
- **Components**: only types marked with `RegisterReplicated` cross, by default each as its newest value
  (`Delivery::Latest`), or as every change ([Ordered components](#ordered-components)). A tag's presence is its value. On a Client they are written with `set`, `add` and `remove`, only when the value differs,
  so observers run. A component the entity inherits from its prefab (`OnInstantiate, Inherit`) and doesn't override isn't
  sent; removing an override on the Server removes the Client's, and its prefab's value shows again. Fields follow the
  rules for [Messages](#what-a-message-can-hold).
- **Size**: one entity's Latest state must fit one unreliable Message (about 1,200 bytes). The largest component that
  doesn't is logged once and left out; the Client keeps what it last had. Make such a type Ordered.
- **Movement** is networking's own state: position, orientation, and scale when it changes. It is read from
  `WorldTransform` for an entity with `WorldTransformOwned` (a physics body), otherwise from `Transform`, and written
  back to the same place. Under a parent it is relative to it ([Links](#links-between-entities)). Velocity isn't sent.
  Add `NoMovementReplication`, to the entity or its prefab, to leave movement to the game.
- **Applying**: spawns, binds, destroys and Ordered changes happen at the start of a Tick, in order with Messages; movement and components
  are written in the Tick's `OnLoad` phase, and only when what the Server sent changes. A Client shows movement a little
  in the past ([Interpolation](#interpolation)); components are written as they arrive.
- **A dynamic body** is still simulated on the Client between updates, so it should rest on the same things there as on
  the Server.
- **A Client's game may destroy** a spawned entity: it isn't spawned again.
- **`Leave`** destroys what the Server spawned and removes every `NetworkIdentity`. The Level's entities are the game's
  to unload.
- **Sending**: a spawn, a bind, a destroy and an Ordered change go on the reliable Lane. Latest state goes on the unreliable Lane every
  `NetworkSettings::sendInterval` Ticks, as what differs from the last send the Client confirmed, split to fit the
  connection. A Client shows each Message as it arrives, whether or not the rest of its send does, and confirms the
  send once it has all of it. A value that changed and changed back is sent until a send without the change is
  confirmed. A Client that has confirmed none of the last 32 sends gets everything again. One send carries about 8 KB
  of entities the Client hasn't confirmed, starting where the last one stopped, so a large world takes several sends to
  go round and each entity still has its turn. A Client whose round trip is longer than 32 sends (about a second) never
  confirms in time, and is sent everything this way throughout. An entity at rest sends nothing. When a send has
  nothing at all to tell, the first three in a row send a short mark saying so instead.

### Interpolation

A Remote Client doesn't show movement as it arrives, which would turn lag, jitter and loss into jumps. It keeps the
states it receives by their Server Tick and shows each entity between two of them, by its **Playback Clock**, which
trails the newest state by `NetworkSettings::interpolationDelaySeconds` (0.1). The delay grows with the link's jitter
and is never less than two send intervals. The clock runs up to 5% fast or slow to stay there, and jumps when it is more
than `clockSnapSeconds` (0.5) out, as after a Level load or a hidden browser tab.

Two poses come of it, from one function of entity and time:

- **On each Tick**, in `OnLoad`, every moving entity is `set` to its pose at that Tick's time. Physics and the game's
  Tick systems read it: collision is against what is shown.
- **Each Frame**, in `PostUpdate`, the pose at `PlaybackClock::tick` is written in place, for drawing. It moves no body.

`InterpolatedPose(entity, serverTick)` gives the same pose at any time the Client still holds.

- **A missing update** is bridged by carrying the position on at its last velocity for `extrapolationSeconds` (0.25),
  then holding it. When the update arrives, the entity moves back over `correctionSeconds` (0.1).
- **A Teleport** is shown as a jump. Call `MarkTeleport(entity)` on the Server whenever the game moves an entity
  somewhere it didn't travel to. A move faster than `teleportSpeed` (60 units a second; 0 turns it off) counts as one
  without being marked.
- **A change of parent** is blended in the world, and happens as the clock reaches it. A parent that is destroyed takes
  effect at once, as the Destroy does.
- **Spawns and destroys** are not delayed: a new entity appears where it was spawned and starts to move when the clock
  gets there.
- **`NoInterpolation`**, on the Client's entity or its prefab, writes an entity's movement as it arrives instead, as a
  game that predicts it wants. Removing it blends the entity back. This includes the entity the Client controls: it is
  interpolated like any other until the game takes it out.

The settings are read in the Remote Client's own world. None of this runs in a Server's.

### Links between entities

**Parents.** `child_of` on the Server moves the Client's entity too, and movement is then relative to the parent, as
`Transform` is. Carrying a prop is no more than that:

```cpp
prop.child_of(carrier);
prop.set<spatial::Transform>({.position = {0.0F, 1.0F, 0.5F}}); // in the carrier's hands
// ... and dropping it
const glm::vec3 at = prop.get<spatial::WorldTransform>().position;
prop.remove(flecs::ChildOf, flecs::Wildcard);
prop.set<spatial::Transform>({.position = at});
```

- The parent and the pose under it are one piece of Latest state, applied together: no Frame shows one without the other.
  Movement is a few dozen bytes, so it always fits a Message with its scale.
- **Set the child's `Transform` when you move it under a parent**, a physics body's included: the engine composes the
  body from it whenever the parent's `Transform` is set. A body's `WorldTransform` is what is read, so wherever it is on
  the Server is what Clients show, and a Client keeps it with its parent between updates. A carried body should not be
  dynamic.
- **A parent that isn't replicated** (no `Replicated`, disabled, or refused): the entity's movement is sent in world
  space and it has no parent on the Client. Replicate a hand or a socket that things are to be carried by.
- **Where it came from needs no word.** A child its prefab or Level brings stays under the parent it has there, replicated
  or not, until the Server moves it. Moved elsewhere and back, it goes back.
- **A parent a Client doesn't have yet**: the entity waits where it was last shown, with no parent, and moves under it
  when it arrives.
- **Destroying** a parent destroys its children, by Flecs's rule, on the Server and so on Clients. What was moved out
  from under it first survives on both, also when both happen in one Frame.
- A Level entity moved to another parent is still bound by the path it had, so a late joiner finds it. It goes back under
  that parent when a Client lets go of it (a Level change, `Leave`, disabling it on the Server), to be unloaded with the
  Level, and what the Server has put under it is left where it is. A child a spawned prefab brought goes with its instance's other copies on `Leave`, wherever it is. Where another
  child of the new parent has its name, a Client takes the name off it until it moves on.
- Under itself, or under something below it, can't be, and a Server that says so is ignored with one log line.
- A child moved out of a spawned instance that has since been destroyed lives on, and later joiners get it. It can't be
  disabled and then enabled again: it logs that what brought it has gone.
- **Move a child a prefab or the Level brings once it has its `NetworkIdentity`.** One moved in the Tick it was made is
  bound by where it is then: a Client can't find it, or finds another child of that name there.

**Entity fields.** A `flecs::entity` field of a Replicated Component, also in a list or a nested struct, names the same
entity on a Client as on the Server. It is sent as the entity's Network Id.

- One that names an entity the Client doesn't have is empty, and is filled when it arrives; one that names an entity
  that isn't replicated stays empty, and is filled if it becomes so. Each filling is a `set`, so observers run.
- When the named entity is destroyed, or stops being replicated, the field becomes empty.
- A `flecs::entity_t` field is a plain number to reflection, and is sent as one, untranslated. So are the bytes of a
  type's own [delta functions](#delta-functions): a whole value is translated, but once a Client has applied a change
  nothing of that component is filled or emptied. Send a `NetworkIdentity`'s id in a change and look it up.
- A Message can't hold an entity: address it with its target.
- No other Flecs pair is sent.

### What each Client may see

**Hiding.** One function per Server world says whether a Client may be sent an entity. With none, everything is sent.

```cpp
networking::SetReplicationFilter(world, [](const flecs::world&, flecs::entity client, flecs::entity candidate) {
	const auto* owner = candidate.try_get<TeamOnly>(); // the game's own, on the Server only
	return owner == nullptr || client.get<Team>().number == owner->team;
});
```

- **When it is asked**: once for each Client and candidate each Frame in which the Server hosts, before anything is sent,
  and the answer holds for all of that Frame's sends. A candidate is a Replicated Entity with no Replicated Entity above
  it. Keep it cheap, and don't change the world in it. The Local Client is never asked about: it plays in the Server's
  world, so a hosting player's game must hide things on screen itself.
- **Children follow their parent**, and what a prefab brought follows its instance too, also after it has been moved
  away.
- **The controlled entity is always sent** (`client.add<networking::Controls>(entity)`), with everything above it in the
  parent chain: a player in a hidden vehicle gets the vehicle, and so what else is in it.
- **An entity that becomes hidden** is destroyed on that Client if the Server spawned it. A Level entity stays as last
  received, without its `NetworkIdentity` and without what was only its owner's. **Shown again**, it is spawned or bound
  again and sent in full, under the same Network Id, and late state of the earlier showing is ignored.
- **Nothing names it to that Client.** Its spawn, state, changes and destroy aren't sent; a `flecs::entity` field naming
  it arrives empty and is filled when it is shown; a Message the Server addresses to it isn't sent to that Client. A
  Message the Client addresses to it runs no handler and counts up `DroppedTargets` on the Client entity, as for a target
  that has gone. The Session goes on, and the Client can't tell the two apart.

**Owner-only components.** A type marked `ownerOnly` goes only to the Client controlling the entity, or one above it in
the parent chain:

```cpp
networking::RegisterReplicated<Ammo>(world, {.ownerOnly = true});
networking::RegisterReplicated<Hand>(world, {.delivery = networking::Delivery::Ordered, .ownerOnly = true});
```

- A Client that stops being the owner, by a change of `Controls` or of parent, has the component removed. A new owner
  gets all of it, also of a type with delta functions.
- An entity that stops being replicated, which a Client keeps, has them removed there too, its owner's among them. The
  owner at the time it is replicated again gets them again.
- A Client that has never been the owner is sent nothing of it, not even its removal, and keeps whatever its own prefab
  or Level file gives.

**What isn't covered:**

- **A destroyed Level entity takes what is under it**, on a Client too. One that had left it, and is hidden from a
  Client or not replicated, is first set down at the root of that Client's world, where it was last shown, by the path
  its Level file gives it. So the Client can tell that it is still there.
- **That a Level entity is gone** is told to every Client, hidden or not, and to those that join later: its path, which
  their own Level file has, its Network Id, and the moment, but no values. So a Client can tell that a pickup it never
  saw has been collected. Spawn from a prefab whatever must vanish in secret.
- **Delta functions' bytes** are the game's own and aren't looked into: don't write into them what names a hidden thing.
- **What was made while visible** may still be on its way: a change of *another* entity that names one hidden a moment
  later, waiting in the queue of a slow link, is sent as it was made.
- **A field of a released Level entity** stays as last received, so it may hold an entity destroyed since. Check
  `is_alive`.
- **Network Ids are counted up**, so a Client can infer from the gaps how many entities have been replicated, though
  nothing of what or where they are.
- **Memory**: the 32 sends remembered are shared by the Clients, each of which keeps beside them only what it got
  differently: which entities it didn't, and the parts of those that went to it otherwise.

### Ordered components

`Delivery::Ordered` delivers every change the Server sends, in order, however large the value is. Use it for what
changes rarely or in bursts, such as a door, or what is too large for Latest.

```cpp
world.component<Door>().member(&Door::open, "open");
networking::RegisterReplicated<Door>(world, {.delivery = networking::Delivery::Ordered});
```

- **A change is what differs from one Tick to the next**, however often Latest state is sent: a door opened in one Tick
  and closed in the next is two changes. Several writes within one Tick are one change, and none if the value ends as it
  began. Removing the component and adding it again are changes too, in the same order.
- **On a Client** each change is its own `set`, `add` or `remove`, merged before the next, so an observer sees every one,
  also when several arrive in one Frame. A Client that joins, or is sent the entity later, gets the value as it is then
  and every change after it. It comes just behind the spawn: an observer of the spawn still sees the prefab's value.
- **Order**: changes travel with spawns, binds, destroys and Messages, so one never arrives before its entity or after
  its destroy. A change for an entity a Client has let go of is ignored. An entity's Latest and Ordered components both
  reach the Server's state, in no particular order relative to each other.
- **Cost**: the value is looked at every Tick. With `==` a copy is compared, which is cheap even for a large value
  (about 0.02 ms for 1 MB), so `==` must compare every reflected field. Without it the value is encoded every Tick, which
  for a long list takes milliseconds (about 14 ms for 1 MB of `int`). Give a large type `==`, or delta functions. It is
  encoded once for each change, whatever the number of Clients.
- **Size**: a change larger than one Message is sent in pieces and put together on the Client, which shows nothing of it
  until it has all of it. One over 16 MiB is logged and not sent.

### Slow links

A Server sends each Remote Client's reliable data only as fast as that Client's link takes it, so that a player joining
a large world over a slow link delays nobody's updates, their own included (ADR 0019). At most 64 KB is on its way at
first, and the amount follows the round trip: it grows while nothing queues and shrinks when something does. Each
Transport is paced the same way. There is nothing to set.

The window is never under 32 KB, which is a quarter of a second of queue at 1 Mbit/s. A link with much jitter or loss
looks queued when it isn't, and a sync there takes longer than it would unpaced.

What a game sees of it, while a Full Sync or a large change is on its way:

- The Level's entities are spawned first, then the rest. Each gets Latest state once the Client has reported it.
- A Message, a destroy and an Ordered change keep their order with spawns, so they wait behind what is queued: 4 s
  behind a 4 MB sync at 8 Mbit/s. Don't count on a Message from the Server arriving promptly while a Client joins.
- An entity destroyed while its spawn still waits is sent to that Client neither way.
- A `Kick`, the goodbyes and keep-alives pass the queue. Messages already sent go with a kick; spawns and changes don't.
- Once a Client has confirmed nothing for a history of sends (about a second), Latest state starts again from nothing,
  a few hundred entities a send, in turn: every entity goes on being updated, less often the larger the world.

### Delta functions

A large list or buffer can send what changed instead. The component remembers that itself, in fields that aren't
reflected:

```cpp
struct Ledger {
	std::vector<int> entries; // reflected
	bool fresh{true};         // not reflected: nothing has been written yet
	std::size_t written{0};
};

networking::RegisterReplicated<Ledger>(world, {.delivery = networking::Delivery::Ordered}, {
	.write = [](Ledger& ledger, std::vector<std::byte>& out) {
		const std::size_t from = std::exchange(ledger.written, ledger.entries.size());
		if (std::exchange(ledger.fresh, false)) {
			return networking::DeltaResult::Whole;
		}
		if (from == ledger.entries.size()) {
			return networking::DeltaResult::Nothing;
		}
		AppendEntries(out, std::span{ledger.entries}.subspan(from));
		return networking::DeltaResult::Change;
	},
	.apply = [](Ledger& ledger, std::span<const std::byte> change) { return ReadEntries(change, ledger.entries); },
});
```

- **`write`** runs once a Tick in a Server's world for each Replicated Entity that owns the component, hosting or not,
  and once more before a Client is sent all of it. `Nothing` costs nothing further: the value isn't compared or encoded.
- **A whole value that can't be sent** (it can't be encoded, or is over 16 MiB) is logged once. No change follows it
  until the whole has gone, which is tried every Tick.
- **`Whole`** sends the reflected value instead of a change. Return it from a component that has never written, as one
  newly `set` over the old: otherwise the replacement is never sent.
- **`apply`** changes a Client's copy, whose observers then run. The bytes are the game's own, the same in both
  encodings, and come from a peer: return `false` for any `write` can't have made, which ends the Session with
  `BadMessage`. Entities in them aren't translated ([Links](#links-between-entities)).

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
- **Targets**: a send takes an optional entity or `NetworkId`, which the handler gets as `target.entity`, the entity of
  its own world. Across the network the target must be replicated. A Client may only name an entity it has been sent,
  and a Client that hasn't been sent the target doesn't get the Message. A Message whose target is gone, or hidden from
  the Client that names it, is dropped ([Hiding](#what-each-client-may-see)).
- **Dropped with a log line**: a send in the wrong role, a send to the Server with the Local Client off, a send from a
  Remote Client with no Session, and a Message larger than the connection carries.

### What a Message can hold

`bool`, integers, `float`, `double`, reflected enums, `std::string`, reflected structs (`glm` vectors and quaternions
included), fixed arrays, and the containers registered with `ecs::RegisterVector`, `RegisterDeque` and `RegisterList`.
A struct with no data is a Message too.

`RegisterMessage` returns an error, and logs it, naming a field that can't be sent: a type without reflection,
`flecs::entity` (which only a [Replicated Component](#links-between-entities) can hold), a set or a map, a bitmask, or a
`char*`.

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
`transport.hpp` states the promises.

`Unacknowledged(connection)` answers how many bytes of reliable Messages are still on this end, unsent or not yet known
to have reached the peer. Every Transport implements it.

`SilentFor(connection)` is optional: a Transport that hears the peer's machine answers how long ago. The in-memory one
can imitate a dead peer (`Vanish`) and a blocked one (`HearPeerMachines`).

`InMemoryTransport` is one listening end that any number of connecting ends join:

```cpp
engine::networking::InMemoryTransport server;
auto client = server.MakeConnectingEnd();
client->Connect("memory"); // Connected and Accepted come from the next Poll() of each end
```

`NetworkConditioner` wraps any Transport to add lag, jitter, loss and a speed limit to what that end sends and
receives. The caller supplies its clock and seed, so a run repeats on every platform:

```cpp
std::chrono::microseconds now{0}; // step it between polls
engine::networking::NetworkConditioner slow(
	server.MakeConnectingEnd(),
	{.lag = std::chrono::milliseconds{100},
	 .jitter = std::chrono::milliseconds{20},
	 .lossPercent = 5.0F,
	 .bytesPerSecond = 1'000'000, // 8 Mbit/s
	 .queueBytes = 256 * 1024},
	[&now] { return now; },
	seed
);
```

With a speed limit, each Message takes its size over the speed to get onto the link and waits for those before it. An
unreliable one that finds more than `queueBytes` waiting is lost, and a reliable one waits. `Change` swaps the settings
while it runs.

A new Transport passes the shared checks before it is used. Give `tests/support/transport_contract.hpp` a
`checks::TransportFixture` that makes its ends, and add it:

```cpp
ADD_TO_TRANSPORT_CONTRACT(MyTransport, MyFixture);
```

The checks themselves (`tests/support/transport_checks.hpp`) need no gtest and never block, so a browser page can run
them one wait at a time.

### Joining by host and port (GameNetworkingSockets)

Desktop only. Register it once at startup, in every program that hosts or joins by address:

```cpp
#include "engine/networking/gns/gns_transport.hpp"

networking::RegisterGnsTransport(world); // after the `networking` module is imported

networking::Host(world, {.port = 27800});              // the Server
networking::Join(world, "game.example.com:27800");     // a joiner
```

- **Addresses** are `host:port`, `[IPv6]:port`, or a host alone, which takes port 27800. A name is looked up without
  blocking the game loop; one that can't be found fails the Join with `NetworkFailure::NoRoute`. A Server that never
  answers fails it with `ServerNotResponding`.
- **`HostOptions::port`** opens a UDP port on every interface. Set `bindAddress` to `"127.0.0.1"` to be reached from
  this machine only, which also keeps Windows Firewall from asking.
- **Security**: connections are encrypted but not authenticated. Someone controlling the network could pose as the
  Server, so don't send real passwords as join data.
- **Silence**: `NetworkSettings::silenceSeconds` ends a connection whose peer's machine stops answering. A peer whose
  game loop is blocked, as by a long Level load, still answers. Only time in which an answer was due counts, that is
  while reliable data waits for its acknowledgement, so both ends may stand still at once.
- **Limits**: a Server holds at most 2 MiB it hasn't polled for each Client; the sender keeps the rest and sends it
  again. The largest reliable Message is 512 KiB, and the largest unreliable one 1200 bytes. The library counts the
  2 MiB for each of its lanes, and with this repo's port (below) a peer gets 3 at most, so a hostile one can make a
  Server hold about 6 MiB.
- A network that blocks UDP blocks this Transport.

#### Building it

The library is `engine_networking_gns` (`game_framework::engine_networking_gns`), built with the option
`ENABLE_NETWORKING_GNS`, off by default. This repo's desktop presets turn it on, and the option adds the vcpkg feature
`networking-gns` by itself. Web builds leave it out.

A game that fetches the Framework has its own `vcpkg.json`, so it:

1. Lists the package (its OpenSSL, protobuf and Abseil come with it):

   ```json
   { "name": "gamenetworkingsockets", "default-features": false, "platform": "!emscripten" }
   ```

2. Takes the Framework's port of it: copy `vcpkg-ports/gamenetworkingsockets/` into its own overlay ports (its
   `vcpkg.json`'s `vcpkg-configuration.overlay-ports`), again at each Framework upgrade. Without it the library accepts
   255 lanes, so a hostile peer can make a Server hold about 500 MiB on one connection. The adapter works either way.
3. Sets the option before it fetches the Framework: `set(ENABLE_NETWORKING_GNS ON)`.
4. Links `game_framework::engine_networking_gns` to its game and its Server.

On Windows the libraries are DLLs that vcpkg copies beside the program; ship them with it.

### WebRTC, given signaling

Desktop only, so far. `engine_networking_webrtc` carries the seam over WebRTC data channels, one per Lane. The two ends
find each other through a signaling object, `ISignaling` (`webrtc/signaling.hpp`), which carries what the
signaling protocol (`services/signaling/PROTOCOL.md`) carries. The Framework has no implementation of it yet, so
there is no adapter to register: make the ends yourself and pass them to `Host` and `Join`.

```cpp
#include "engine/networking/webrtc/webrtc_transport.hpp"

networking::Host(world, {.transports = {networking::WebRtcTransport::MakeListeningEnd(serverSignaling)}});
networking::Join(
	world,
	networking::JoinTarget{std::shared_ptr<networking::ITransport>(
		networking::WebRtcTransport::MakeConnectingEnd(clientSignaling)
	)}
);
```

- **Signaling** is polled from the end's `Poll()`. The connecting end offers once it is given the ICE servers, the
  listening end answers, and candidates trickle. A connecting end connects once and ignores the address.
- **Largest Messages**: 256 KiB reliable, or less when the peer says it takes less; 1150 bytes unreliable, which is one
  packet. A peer that says it takes less than that is refused. A longer one from a peer ends the connection. The library would cut it short and deliver it, so its own limit
  is set one byte above ours.
- **Limits**: a Server holds at most 2 MiB (2048 Messages) of reliable data it hasn't polled for each Client, and ends
  the connection past it, since the library can't hold a sender back. Of unreliable data it holds 256 KiB, dropping the
  oldest. A connecting end holds 64 MiB and 4 MiB. `WebRtcSettings::sendQueueBytes` bounds what waits to be sent.
- **Closing** sends the reason as a last message of the adapter's own, and closes once the peer's library has answered.
  A destroyed end allows half a second for that, which all its connections share.
- **Opening** has `WebRtcSettings::setupTimeout` (15 s), which ends before the module's 20 s join limit. A connecting
  end that has the Server's answer by then, and no connection, reports `NoRoute`. A Server that never answered is
  `ServerNotResponding`, and signaling that never came is `ServiceUnreachable`.
- **Candidates**: a connection takes 32 of its peer's, those in the description included. `libdatachannel` looks each
  host name up on a thread of its own, so a listening end looks up at most 4, all ending in `.local` (how a browser
  hides its address), and drops other host names.
- **Silence**: the adapter asks its peer whether it is there, up to once a second, and the peer's library thread answers,
  so a blocked game loop isn't taken for a lost one. The library's own signs can't be used: ICE consent checks and SCTP
  heartbeats are both answered below the game loop, but neither `libjuice` nor `libdatachannel` says when one was last
  answered. Only time with a question outstanding counts, so an end whose own loop stood still doesn't blame its peer.
  A send queue that drains counts as hearing the peer too. `libjuice` also ends a connection whose consent checks go
  unanswered for 30 seconds, whatever the setting.
- **Address**: `RemoteAddress` is the other end of the ICE candidate pair in use, as `ip:port`, read when the connection
  opens. A player who came through a Relay shows the Relay's.
- **Relay**: `libjuice` reaches a Relay over UDP only, so a desktop player whose network blocks UDP can't connect.
- **Security**: connections are encrypted (DTLS), and only as trustworthy as the signaling that brought them together.
- **One interface**: `WebRtcSettings::bindAddress` set to `"127.0.0.1"` keeps a connection on this machine, which also
  keeps Windows Firewall from asking.

#### Building it

The library is `game_framework::engine_networking_webrtc`, built with the option `ENABLE_NETWORKING_WEBRTC`, off by
default. This repo's desktop presets turn it on, and the option adds the vcpkg feature `networking-webrtc` by itself.
Web builds leave it out.

A game that fetches the Framework:

1. Lists the package in its `vcpkg.json` (`libjuice`, `usrsctp`, `plog` and OpenSSL come with it):

   ```json
   { "name": "libdatachannel", "default-features": false, "features": ["ws"], "platform": "!emscripten" }
   ```

2. Takes the Framework's port of it: copy `vcpkg-ports/libdatachannel/` into its own overlay ports, again at each
   Framework upgrade. It links the library statically; upstream's DLL clashes at link time with other code that uses
   `std::vector<std::byte>`.
3. Sets the option before it fetches the Framework: `set(ENABLE_NETWORKING_WEBRTC ON)`.
4. Links `game_framework::engine_networking_webrtc` to its game and its Server.
