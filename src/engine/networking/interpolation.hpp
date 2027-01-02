#pragma once

// Internal to the networking module: how a Remote Client shows replicated movement. Each entity keeps the states it
// has received by their Server Tick, and one function of entity and time gives where it is: a Tick writes that at its
// own time, for collision, and every Frame writes it again at the Playback Clock's, for drawing. Movement is kept in the
// space it was sent in, and blended in the world across a change of parent.

#include <chrono>
#include <cstdint>
#include <deque>
#include <optional>

#include <flecs.h>
#include <glm/glm.hpp>

#include "movement.hpp"

namespace engine::networking {

struct ClientReplication;

struct Sample {
	double tick{0.0};
	Movement movement;
};

// What a Remote Client keeps to show one entity.
struct Track {
	std::deque<Sample> samples; // by Tick
	// The Server's word for where it was then, before any correction.
	double shownAt{0.0};
	glm::vec3 shown{0.0F};  // where that put it, correction included
	bool pastNewest{false}; // that was past the newest state, so a late one may show it to be wrong
	std::uint8_t teleports{0};
	// The move back from a wrong Extrapolation still to be made, and the Tick it began.
	glm::vec3 correction{0.0F};
	double correctedAt{0.0};
	// What the last Tick and the last write of either kind put on the entity, under `parent`.
	std::optional<spatial::Transform> ticked;
	std::optional<spatial::Transform> written;
	flecs::entity_t parent{0};
	bool suspended{false}; // NoInterpolation was on it when last looked at
};

// The Playback Clock, and what it knows of the Server's.
struct ClockState {
	bool started{false};
	double tick{0.0};
	std::uint32_t newest{0}; // the newest Server Tick heard of
	// Of the Server's time less this world's, in seconds: the greatest lately seen, which is that of a state hardly
	// delayed, and how far short of it others have lately fallen.
	double ahead{0.0};
	double jitter{0.0};
	std::chrono::microseconds heard{0};
	std::chrono::microseconds advanced{0};
};

// Forgets what was shown, for an entity that has changed parent or been written by something else.
void Restart(Track& track, flecs::entity_t parent);

// A state or quiet mark of Server Tick `tick` has arrived.
void HearServerTick(const flecs::world& world, ClientReplication& client, std::uint32_t tick);

// Moves the Playback Clock on to this Frame.
void AdvancePlaybackClock(const flecs::world& world, ClientReplication& client);

// Adds what is now known of `id`'s movement at `tick`, which is newer than all it holds.
void AddSample(ClientReplication& client, NetworkId id, std::uint32_t tick, const Parts& parts);

// Starts `id` over at where a Spawn or Bind puts it.
void StartTrack(ClientReplication& client, NetworkId id, std::uint32_t since, const Parts& parts);

// The Server has moved `id` off what is about to be destroyed: it goes there now, from where it is shown.
void DetachTrack(
	const flecs::world& world,
	flecs::world& stage,
	ClientReplication& client,
	NetworkId id,
	flecs::entity_t entity,
	std::uint32_t tick,
	const Parts& parts
);

// Whether `entity`'s movement is written from its samples rather than as it arrives.
bool IsInterpolated(const flecs::world& world, const ClientReplication& client, NetworkId id, flecs::entity_t entity);

// The Tick's pose, for every interpolated entity, set so that physics takes it. Runs in an immediate system.
void WriteTickPoses(const flecs::world& world, flecs::world& stage, ClientReplication& client);

// The drawing pose, written in place so that no body is moved.
void WriteDrawPoses(const flecs::world& world, ClientReplication& client);

} // namespace engine::networking
