# Networking test library

**Experimental**, like the networking module. `NetworkTestWorlds` runs a Server world and any number of Remote Client
worlds in one process, joined by the in-memory Transport and stepped on a test clock. It needs no window, socket or
wall clock, and no particular test framework.

## Linking it

The target is `game_framework::networking_testing`. It brings `engine_lib` with it and is built only when something
links it. In a game's `CMakeLists.txt`, whether the game is in this repository or fetches the Framework:

```cmake
add_executable(my_game_network_test tests/network_test.cpp)
target_link_libraries(my_game_network_test PRIVATE game_framework::networking_testing GTest::gtest_main)
```

## Using it

```cpp
#include "engine_testing/networking/network_test_worlds.hpp"

// Runs in every world, with the `networking` module imported.
void MyGame(engine::EngineContext& context) {
	context.GetWorld()->import<MyGameModule>(); // registers the game's Messages and join data
}

engine_testing::NetworkTestWorlds worlds{MyGame};
worlds.Host();                                                  // the Server, until now offline, opens
flecs::world& ann = worlds.AddRemoteClient(PlayerInfo{"ann"}); // a second world that joins it

const bool joined = worlds.StepUntil([&] {
	return ann.get<engine::networking::NetworkStatus>().progress == engine::networking::JoinProgress::Joined;
});
```

- **Worlds**: `Server()` is made by the constructor. `AddRemoteClient` makes a world and joins it. `AddWorld` makes one
  that has joined nothing; pass `Connection()` to `networking::Join` when it should.
- **Time**: `Step(n)` advances the test clock one Tick's worth at a time, running one Frame of every world, Server
  first. `StepUntil(done, maxFrames)` returns false when `done` never held. `Elapse(time)` lets time pass with no world
  running, as a Level load does.
- **A bad network**: `NetworkTestSettings::network` adds lag, jitter, loss and a speed limit to every connection, and `seed` makes a
  run repeat: `NetworkTestWorlds worlds{MyGame, {.network = {.lag = 100ms, .lossPercent = 5.0F}}};`
- **Ending things**: `Remove(world)` and `RemoveServer()` destroy a world, which closes its connections.
