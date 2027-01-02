# Networking Glossary

The networking module's vocabulary. It builds on the engine glossary (`docs/GLOSSARY.md`: Tick, Level, Module) without
redefining it. The module is experimental, and some terms name what it doesn't have yet.

## Language

**Server**:
The world that owns a networked game's true simulation state, whichever process it runs in. A player may play in it
directly, as its Local Client.
_Avoid_: host (as a noun), authority (as a noun), backend

**Client**:
One participant a Server knows: its Local Client or a Remote Client. It asks for changes only through Commands.
_Avoid_: player (a game decides what a Player is), peer, frontend

**Local Client**:
The Client that plays in the Server's own world, with no Transport between them. A Server has one or none.
_Avoid_: host player, listen client

**Remote Client**:
A Client with a world of its own, which joined the Server over a Transport and shows the Server's state.
_Avoid_: guest, networked client

**Integrated Server**:
A Server with a Local Client. It may be private, for offline play, or opened to others by Hosting.
_Avoid_: listen server, local server, peer-to-peer

**Dedicated Server**:
A Server with no Local Client. It is normally headless, but not every headless world is a Server.
_Avoid_: headless server, server binary

**Hosting**:
Opening an Integrated Server so other Clients can join it. "Host" is a verb only.
_Avoid_: peer-to-peer, the host

**Session**:
One Remote Client's time with one Server, from joining it to leaving or losing it. A world can have many, one after
another.
_Avoid_: match, room, lobby, connection (one link a Transport carries)

**Frozen**:
A Remote Client whose Session ended without its leaving: it shows the last state, and simulates nothing.
_Avoid_: paused, disconnected

**Level Entity**:
An entity that is part of the Level, as opposed to one spawned during play. It outlives the Client that controls it.
_Avoid_: static entity, map entity

**Join Data**:
A struct the game defines, carried in every join request and kept on the Client entity.
_Avoid_: credentials, login, username

**Welcome**:
The Server's answer to a joiner it accepts. The joiner's world becomes a Remote Client when it arrives.
_Avoid_: join response, handshake (the whole exchange)

**Build Fingerprint**:
A number both ends compute from what they must agree on to talk. A joiner whose number differs is refused.
_Avoid_: version number, checksum

**Transport**:
Whatever carries Messages between Clients and a Server, on two Lanes.
_Avoid_: socket, network layer

**Lane**:
One of a Transport's two ways to send. On the reliable lane every Message arrives once and in order; on the unreliable
lane it arrives once or not at all, possibly out of order.
_Avoid_: channel

**Network Conditioner**:
A Transport that wraps another to imitate a worse network, with lag, jitter, loss and a speed limit. Its randomness comes from a
seed, so a run repeats.
_Avoid_: network simulator, fake lag

**Join Code**:
A short code that stands for one open Server, which a player enters to join it.
_Avoid_: room code, invite, lobby id

**Signaling Service**:
The service that gives out Join Codes and introduces a Client to a Server so they can connect. It carries no game
traffic. A Client needs it only until connected; the Server stays in touch with it while it accepts joiners by code.
_Avoid_: matchmaker, lobby server, master server

**Relay**:
A machine that forwards a Session's traffic when Client and Server can't reach each other directly. It never reads or
changes game state.
_Avoid_: proxy, Dedicated Server

**Message**:
One typed unit sent between a Client and a Server, in either direction. It may be addressed to one Replicated Entity.
_Avoid_: packet, event (Flecs' term), RPC

**Command**:
A Message from a Client asking the Server to change simulation state. The Server checks each one and may reject it.
_Avoid_: request, RPC, action (an Action is an input)

**Replicated Entity**:
An entity that has opted in to existing on Clients as well as on the Server. Its movement and its Replicated Components
are sent.
_Avoid_: networked entity, synced entity

**Replicated Component**:
A component type that has opted in to being sent from Server to Client, as Latest or Ordered Replication, on every
Replicated Entity that has it.
_Avoid_: networked component, synced component

**Owner-only Component**:
A Replicated Component sent only to the Client that controls the entity, or that controls an entity it is parented under.
_Avoid_: private component, local component

**Latest Replication**:
Replication that promises a Client the newest value and may skip those in between. For state that changes continuously,
such as a position.
_Avoid_: snapshot replication, unreliable replication

**Ordered Replication**:
Replication that promises a Client every change the Server sends, in order. For state that changes rarely or in bursts,
such as a door opening.
_Avoid_: stream replication, reliable replication, event replication

**Network Id**:
The number a Server gives a replicated entity, naming it the same way in every Client. Flecs entity ids differ per
world.
_Avoid_: entity id, net id

**Baseline**:
The Replicated Component state a Server knows a given Client holds.
_Avoid_: snapshot, shadow state

**Delta Update**:
A Message holding only what changed between a Client's Baseline and the current state that Client may receive.
_Avoid_: diff, patch

**Full Sync**:
All the state a Client may receive and doesn't already have from the Level it loaded, sent when it joins or has fallen
too far behind for a Delta Update.
_Avoid_: resync, keyframe

**Pacing**:
Holding a Client's reliable Messages back on the Server so that no more is on its way than its link takes without
queueing.
_Avoid_: throttling, rate limiting (a limit on what a Client sends)

**Playback Clock**:
A Client's clock for showing replicated entities: a Server Tick that trails the newest one received, so there are
normally two states to show between.
_Avoid_: render time, interpolation time

**Interpolation**:
Showing a replicated entity between two received states, at the Playback Clock's time.
_Avoid_: tweening, smoothing

**Extrapolation**:
Estimating a replicated entity past its newest received state, for a limited time, when no update has arrived.
_Avoid_: dead reckoning, prediction (a Client running its own Commands early, which each game writes)

**Teleport**:
A move an entity didn't travel, marked by the Server or too fast to be motion, shown as a jump and never a slide.
_Avoid_: warp, snap
