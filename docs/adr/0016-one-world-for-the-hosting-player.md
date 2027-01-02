# A hosting player plays in the Server's own world

A player who hosts, or plays offline, plays in the world that owns the simulation, as a Local Client with no Transport.
Trillek runs two worlds instead, a Client's and an Integrated Server's, joined by an in-memory link. One world costs one
simulation, which matters most on a browser host, and a running single-player game can be opened to others in place.

## Considered options

- **Two worlds, as trillek**: the hosting player runs the same code as everyone who joins, so bugs in that code show up
  while playing alone. Rejected for its cost and because opening a game would mean moving to another world.
- **Both, chosen per game**: rejected, since every feature and test would need both.

## Consequences

- Gameplay sends Commands and Messages the same way in every role; a Local Client's skip the network.
- Systems are tagged by role, since one world can be a Server at one time and a Remote Client at another.
- Prediction and interpolation don't run for the hosting player, so tests must cover a Remote Client separately.
- Moving trillek onto the module means merging its two worlds.
