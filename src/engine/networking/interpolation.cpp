#include "interpolation.hpp"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include "engine/fixed_step/fixed_step_components.hpp"
#include "engine/spatial/spatial.hpp"
#include "replicated_components.hpp"
#include "replication.hpp"
#include "replication_shared.hpp"
#include "session.hpp"

namespace engine::networking {

namespace {

// How much faster or slower than the Server the clock runs to close on where it should be.
constexpr double kDrift = 0.05;
// How fast a delay grown for jitter shrinks again, and the server's time estimate forgets, in seconds a second.
constexpr double kForget = 0.02;
// The most jitter allowed for, in seconds.
constexpr double kMostJitter = 0.5;
// The states kept of one entity, however far behind the clock is.
constexpr std::size_t kMostSamples = 64;

double TickRate(const flecs::world& world) {
	if (!ecs::HasSingleton<fixed_step::FixedStepConfig>(world)) {
		return 60.0;
	}
	return std::max(world.get<fixed_step::FixedStepConfig>().tick_rate, 1);
}

bool Same(const spatial::Transform& a, const spatial::Transform& b) {
	return a.position == b.position && a.rotation == b.rotation && a.scale == b.scale;
}

// A sample's pose, in one space.
struct Placed {
	glm::vec3 position{0.0F};
	glm::quat orientation{1.0F, 0.0F, 0.0F, 0.0F};
	glm::vec3 scale{1.0F};
};

Placed Blend(const Placed& a, const Placed& b, const float t) {
	// slerp takes the short way round.
	return {
		.position = glm::mix(a.position, b.position, t),
		.orientation = glm::slerp(a.orientation, b.orientation, t),
		.scale = glm::mix(a.scale, b.scale, t),
	};
}

// The parent a placement stands for. Nothing while it isn't here.
std::optional<flecs::entity_t> ParentFor(
	const flecs::world& world,
	const ClientReplication& client,
	const NetworkId id,
	const flecs::entity entity,
	const Placement& placement
) {
	if (placement.place == Place::World) {
		return 0;
	}
	if (placement.place == Place::Child) {
		const auto found = client.entities.find(placement.parent);
		if (found == client.entities.end() || !world.is_alive(found->second)) {
			return std::nullopt;
		}
		return found->second;
	}
	// One never moved is where it belongs, whatever its parent is.
	if (!client.placed.contains(id)) {
		return entity.parent().id();
	}
	const auto home = client.homes.find(id);
	return home != client.homes.end() && world.is_alive(home->second) ? home->second : 0;
}

glm::mat4 Above(const flecs::world& world, const flecs::entity_t parent) {
	return parent == 0 ? glm::mat4{1.0F} : WorldMatrix(world, world.entity(parent));
}

// `pose`, which is under `from`, as seen from under `to`.
Placed Convert(const flecs::world& world, const Placed& pose, const flecs::entity_t from, const flecs::entity_t to) {
	if (from == to) {
		return pose;
	}
	const glm::mat4 local = glm::translate(glm::mat4{1.0F}, pose.position)
							* glm::mat4_cast(pose.orientation)
							* glm::scale(glm::mat4{1.0F}, pose.scale);
	const glm::mat4 above = Above(world, to);
	glm::mat4 matrix = Above(world, from) * local;
	if (glm::determinant(above) != 0.0F) {
		matrix = glm::inverse(above) * matrix;
	}
	spatial::WorldTransform taken;
	spatial::DecomposeWorldTransform(matrix, taken);
	return {.position = taken.position, .orientation = taken.orientation, .scale = taken.scale};
}

struct Evaluation {
	spatial::Transform local; // under the parent the entity has now
	glm::vec3 raw{0.0F};      // the position before any correction
	std::uint8_t teleports{0};
	bool pastNewest{false};
};

// Where `track` puts its entity at `tick`, corrections aside. Nothing while it has no pose or a parent isn't here.
std::optional<Evaluation> Evaluate(
	const flecs::world& world,
	const ClientReplication& client,
	const NetworkId id,
	const flecs::entity entity,
	const Track& track,
	const double tick
) {
	if (track.samples.empty()) {
		return std::nullopt;
	}
	const auto& settings = world.get<NetworkSettings>();
	const double rate = TickRate(world);
	const flecs::entity_t current = entity.parent().id();
	const auto held = LocalTransform(world, entity);
	if (!held) {
		return std::nullopt;
	}
	const glm::quat heldOrientation = spatial::EulerToQuat(held->rotation);

	const auto at = [&](const Sample& sample) -> std::optional<Placed> {
		const auto parent = ParentFor(world, client, id, entity, sample.movement.placement);
		if (!parent || (!sample.movement.pose && !sample.movement.scale)) {
			return std::nullopt;
		}
		Placed placed{.position = held->position, .orientation = heldOrientation, .scale = held->scale};
		if (sample.movement.pose) {
			placed.position = sample.movement.pose->position;
			placed.orientation = sample.movement.pose->orientation;
		}
		if (sample.movement.scale) {
			placed.scale = *sample.movement.scale;
		}
		return Convert(world, placed, *parent, current);
	};
	// A move the entity didn't travel, which is never blended.
	const auto jumps = [&](const Sample& a, const Placed& from, const Sample& b, const Placed& to) {
		if (a.movement.teleports != b.movement.teleports) {
			return true;
		}
		const glm::mat4 above = Above(world, current);
		const float distance = glm::length(glm::vec3(above * glm::vec4(to.position - from.position, 0.0F)));
		const double seconds = (b.tick - a.tick) / rate;
		return settings.teleportSpeed > 0.0F && distance > settings.teleportSpeed * seconds;
	};

	const auto later = std::ranges::upper_bound(track.samples, tick, {}, &Sample::tick);
	const auto from = later == track.samples.begin() ? later : std::prev(later);
	std::optional<Placed> result = at(*from);
	if (!result) {
		return std::nullopt;
	}
	Evaluation evaluation{.teleports = from->movement.teleports};
	if (later != track.samples.end()) {
		if (tick > from->tick) {
			const auto to = at(*later);
			if (to && !jumps(*from, *result, *later, *to)) {
				const auto t = static_cast<float>((tick - from->tick) / (later->tick - from->tick));
				result = Blend(*result, *to, t);
			}
		}
	}
	// Past the newest state: carried on, unless the Server is known to have had it there since.
	else if (tick > from->tick) {
		evaluation.pastNewest = true;
		if (static_cast<double>(client.unchangedTick) > from->tick || from == track.samples.begin()) {
			evaluation.raw = result->position;
			evaluation.local = {
				.position = result->position,
				.rotation = spatial::QuatToEuler(result->orientation),
				.scale = result->scale,
			};
			return evaluation;
		}
		const auto before = std::prev(from);
		const auto previous = at(*before);
		if (previous
			&& before->movement.placement == from->movement.placement
			&& !jumps(*before, *previous, *from, *result)) {
			const double ahead = std::min(tick - from->tick, settings.extrapolationSeconds * rate);
			const auto share = static_cast<float>(ahead / (from->tick - before->tick));
			result->position += (result->position - previous->position) * share;
		}
	}
	evaluation.raw = result->position;
	evaluation.local = {
		.position = result->position,
		.rotation = spatial::QuatToEuler(result->orientation),
		.scale = result->scale,
	};
	return evaluation;
}

// The part of the correction still to be made at `tick`.
glm::vec3 Correction(const flecs::world& world, const Track& track, const double tick) {
	const double length = world.get<NetworkSettings>().correctionSeconds * TickRate(world);
	if (length <= 0.0) {
		return glm::vec3{0.0F};
	}
	const double left = 1.0 - std::max(tick - track.correctedAt, 0.0) / length;
	return track.correction * static_cast<float>(std::max(left, 0.0));
}

// Evaluate, and what showing it changes: where states that arrived since the last show the entity was carried wrongly,
// it moves back over a short time.
std::optional<spatial::Transform> Show(
	const flecs::world& world,
	const ClientReplication& client,
	const NetworkId id,
	const flecs::entity entity,
	Track& track,
	const double tick
) {
	auto now = Evaluate(world, client, id, entity, track, tick);
	if (!now) {
		return std::nullopt;
	}
	if (track.pastNewest) {
		const auto then = Evaluate(world, client, id, entity, track, track.shownAt);
		if (then && then->teleports == track.teleports) {
			const glm::vec3 wrong = track.shown - (then->raw + Correction(world, track, track.shownAt));
			const auto& settings = world.get<NetworkSettings>();
			// One further out than anything travels in that time was a Teleport, and stays a jump.
			const float most = settings.teleportSpeed * settings.extrapolationSeconds;
			if (glm::dot(wrong, wrong) > 1e-10F && (most <= 0.0F || glm::length(wrong) <= most)) {
				track.correction = track.shown - then->raw;
				track.correctedAt = track.shownAt;
			}
		}
	}
	if (now->teleports != track.teleports) {
		track.correction = glm::vec3{0.0F};
	}
	now->local.position += Correction(world, track, tick);
	track.shownAt = tick;
	track.shown = now->local.position;
	track.pastNewest = now->pastNewest;
	track.teleports = now->teleports;
	return now->local;
}

// The Server Tick the Tick now running stands for: as far behind the Frame's as this Tick is behind the Frame.
double TickTime(const flecs::world& world, const ClientReplication& client) {
	double behind = 0.0;
	if (ecs::HasSingleton<fixed_step::FixedStepState>(world)) {
		const double dt = world.get<fixed_step::FixedStepConfig>().TickDeltaTime();
		behind = std::max(world.get<fixed_step::FixedStepState>().accumulator - dt, 0.0);
	}
	return client.clock.tick - behind * TickRate(world);
}

// The entities to show, each after what it is under.
std::vector<std::pair<int, NetworkId>> Shown(const flecs::world& world, const ClientReplication& client) {
	std::vector<std::pair<int, NetworkId>> shown;
	shown.reserve(client.tracks.size());
	for (const auto& [id, track] : client.tracks) {
		const auto found = client.entities.find(id);
		// One whose Spawn or Bind is still to be applied may have the entity of an earlier showing.
		if (found == client.entities.end() || client.arriving.contains(id) || !world.is_alive(found->second)) {
			continue;
		}
		int depth = 0;
		for (flecs::entity above = world.entity(found->second).parent(); above; above = above.parent()) {
			++depth;
		}
		shown.emplace_back(depth, id);
	}
	std::ranges::stable_sort(shown, {}, [](const auto& entry) { return entry.first; });
	return shown;
}

} // namespace

void Restart(Track& track, const flecs::entity_t parent) {
	track.parent = parent;
	track.ticked.reset();
	track.written.reset();
	track.pastNewest = false;
	track.correction = glm::vec3{0.0F};
}

void HearServerTick(const flecs::world& world, ClientReplication& client, const std::uint32_t tick) {
	ClockState& clock = client.clock;
	if (tick <= clock.newest) {
		return;
	}
	const std::chrono::microseconds now = world.get<NetworkClock>().now();
	const double ahead = tick / TickRate(world) - std::chrono::duration<double>(now).count();
	const double elapsed = std::chrono::duration<double>(now - clock.heard).count();
	const double snap = world.get<NetworkSettings>().clockSnapSeconds;
	if (clock.newest == 0 || std::abs(ahead - clock.ahead) > snap) {
		clock.ahead = ahead;
		clock.jitter = 0.0;
	}
	else {
		clock.ahead = std::max(ahead, clock.ahead - kForget * elapsed);
		clock.jitter = std::min(std::max(clock.ahead - ahead, clock.jitter - kForget * elapsed), kMostJitter);
	}
	clock.newest = tick;
	clock.heard = now;
}

void AdvancePlaybackClock(const flecs::world& world, ClientReplication& client) {
	ClockState& clock = client.clock;
	if (clock.newest == 0) {
		return;
	}
	const auto& settings = world.get<NetworkSettings>();
	const std::chrono::microseconds now = world.get<NetworkClock>().now();
	const double rate = TickRate(world);
	const double interval = std::max(SessionOf(world).sendInterval, 1) / rate;
	const double delay =
		std::max(static_cast<double>(settings.interpolationDelaySeconds), 2.0 * interval + clock.jitter);
	const double target = (std::chrono::duration<double>(now).count() + clock.ahead - delay) * rate;
	const double elapsed = std::chrono::duration<double>(now - clock.advanced).count();
	const double next = clock.tick + elapsed * rate;
	const double error = (target - next) / rate;
	if (!clock.started || std::abs(error) > settings.clockSnapSeconds) {
		clock.tick = target;
		// What was shown before a jump, perhaps back in time, is nothing to move back from.
		for (auto& [id, track] : client.tracks) {
			track.pastNewest = false;
			track.correction = glm::vec3{0.0F};
		}
	}
	else {
		clock.tick = next + std::clamp(error, -kDrift, kDrift) * elapsed * rate;
	}
	clock.started = true;
	clock.advanced = now;
	if (ecs::IsRegistered<PlaybackClock>(world)) {
		const PlaybackClock shown{.tick = clock.tick, .delaySeconds = static_cast<float>(delay)};
		if (auto* held = world.try_get_mut<PlaybackClock>()) {
			*held = shown;
		}
		else {
			world.set<PlaybackClock>(shown);
		}
	}
}

void AddSample(ClientReplication& client, const NetworkId id, const std::uint32_t tick, const Parts& parts) {
	auto movement = MovementIn(parts);
	if (!movement) {
		return;
	}
	auto& samples = client.tracks[id].samples;
	if (!samples.empty()) {
		if (tick <= samples.back().tick) {
			return;
		}
		// Nothing was sent for it while it didn't change, so it was still where it was at the last Tick known of.
		if (client.unchangedTick > samples.back().tick && client.unchangedTick < tick) {
			samples.push_back({.tick = static_cast<double>(client.unchangedTick), .movement = samples.back().movement});
		}
	}
	samples.push_back({.tick = static_cast<double>(tick), .movement = std::move(*movement)});
	while (samples.size() > kMostSamples) {
		samples.pop_front();
	}
}

void StartTrack(ClientReplication& client, const NetworkId id, const std::uint32_t since, const Parts& parts) {
	client.tracks.erase(id);
	AddSample(client, id, std::max(since, client.clock.newest), parts);
}

bool IsInterpolated(
	const flecs::world& world,
	const ClientReplication& client,
	const NetworkId id,
	const flecs::entity_t entity
) {
	return client.tracks.contains(id)
		   && !(ecs::IsRegistered<NoInterpolation>(world) && world.entity(entity).has<NoInterpolation>());
}

void DetachTrack(
	const flecs::world& world,
	flecs::world& stage,
	ClientReplication& client,
	const NetworkId id,
	const flecs::entity_t entity,
	const std::uint32_t tick,
	const Parts& parts
) {
	const auto movement = MovementIn(parts);
	if (!movement) {
		return;
	}
	// Moves it under its new parent where it is shown, then from there to where the Server has it.
	const flecs::entity before = world.entity(entity);
	const auto parent = ParentFor(world, client, id, before, movement->placement);
	bool cycle = false; // which PlaceUnder refuses, and reports
	for (flecs::entity above = parent && *parent != 0 ? world.entity(*parent) : flecs::entity{}; above;
		 above = above.parent()) {
		cycle = cycle || above == before;
	}
	if (parent && !cycle && *parent != before.parent().id()) {
		ReparentInPlace(world, stage, entity, *parent, client.names);
		stage.merge();
	}
	PlaceUnder(world, stage, client, id, entity, movement->placement);
	stage.merge();
	Track& track = client.tracks[id];
	const double from = std::min(TickTime(world, client), static_cast<double>(tick) - 1.0);
	track.samples.clear();
	const flecs::entity current = world.entity(entity);
	if (const auto held = LocalTransform(world, current)) {
		Movement here = *movement;
		here.pose = Pose{.position = held->position, .orientation = spatial::EulerToQuat(held->rotation)};
		here.scale = held->scale;
		// `here` is under the parent it has now, whichever the Server's word for that is.
		if (ParentFor(world, client, id, current, here.placement) == current.parent().id()) {
			track.samples.push_back({.tick = from, .movement = std::move(here)});
		}
	}
	track.samples.push_back({.tick = static_cast<double>(tick), .movement = *movement});
	Restart(track, current.parent().id());
}

void WriteTickPoses(const flecs::world& world, flecs::world& stage, ClientReplication& client) {
	if (client.tracks.empty() || !ecs::IsRegistered<spatial::Transform>(world)) {
		return;
	}
	const double tick = TickTime(world, client);
	const double interval = std::max(SessionOf(world).sendInterval, 1);
	int merged = 0;
	for (const auto& [depth, id] : Shown(world, client)) {
		Track& track = client.tracks.at(id);
		const flecs::entity_t entity = client.entities.at(id);
		if (!IsInterpolated(world, client, id, entity)) {
			if (!track.suspended) {
				track.suspended = true;
				client.unwritten = true; // so that the newest movement is written
			}
			continue;
		}
		// The two newest at or before this Tick are kept: Extrapolation takes the velocity from them.
		while (track.samples.size() > 2 && track.samples[2].tick <= tick - interval) {
			track.samples.pop_front();
		}
		if (depth != merged) {
			stage.merge(); // what it is under was written a moment ago
			merged = depth;
		}
		// A change of parent takes effect as the clock reaches it.
		const auto later = std::ranges::upper_bound(track.samples, tick, {}, &Sample::tick);
		if (later != track.samples.begin()) {
			const Placement wanted = std::prev(later)->movement.placement;
			const auto last = client.placed.find(id);
			if (wanted != (last == client.placed.end() ? Placement{} : last->second)) {
				PlaceUnder(world, stage, client, id, entity, wanted);
				stage.merge();
				// Even back under the parent it had at the last Tick, it may have been left anywhere meanwhile.
				Restart(track, world.entity(entity).parent().id());
			}
		}
		const flecs::entity current = world.entity(entity);
		if (current.parent().id() != track.parent) {
			Restart(track, current.parent().id());
		}
		if (track.suspended) {
			// Handed back: from where the game left it to where it is shown.
			track.suspended = false;
			Restart(track, current.parent().id());
			const auto held = LocalTransform(world, current);
			const auto target = Evaluate(world, client, id, current, track, tick);
			if (held && target) {
				track.correction = held->position - target->raw;
				track.correctedAt = tick;
				track.teleports = target->teleports;
			}
		}
		const auto local = Show(world, client, id, current, track, tick);
		// Only what differs from the last Tick's: one at rest is left to whatever else moves it here.
		if (local && (!track.ticked || !Same(*local, *track.ticked))) {
			// The first of an entity that is already there changes nothing, so writes nothing.
			const auto held = track.ticked || track.written ? std::nullopt : LocalTransform(world, current);
			if (!held || !Same(*local, *held)) {
				WriteLocal(world, stage, current, current.parent(), *local);
				track.written = local;
			}
			track.ticked = local;
		}
	}
	stage.merge();
}

void WriteDrawPoses(const flecs::world& world, ClientReplication& client) {
	if (client.tracks.empty() || !ecs::IsRegistered<spatial::Transform>(world)) {
		return;
	}
	const bool bodies = ecs::IsRegistered<spatial::WorldTransformOwned>(world);
	for (const auto& [depth, id] : Shown(world, client)) {
		Track& track = client.tracks.at(id);
		const flecs::entity entity = world.entity(client.entities.at(id));
		if (track.suspended || !IsInterpolated(world, client, id, entity) || entity.parent().id() != track.parent) {
			continue;
		}
		const auto local = Show(world, client, id, entity, track, client.clock.tick);
		const bool owned = bodies && entity.has<spatial::WorldTransformOwned>();
		// A body under a parent is composed again even where it hasn't moved under it, as the parent may have.
		if (!local || (track.written && Same(*local, *track.written) && !(owned && depth > 0))) {
			continue;
		}
		track.written = local;
		// In place: a set, or a marked change, would move a body from where the Tick put it.
		if (!owned || depth > 0) {
			if (auto* transform = entity.try_get_mut<spatial::Transform>()) {
				*transform = *local;
			}
		}
		if (owned) {
			if (auto* transform = entity.try_get_mut<spatial::WorldTransform>()) {
				spatial::WorldTransform composed;
				spatial::ComposeWorldTransform(*local, nullptr, composed);
				if (depth > 0) {
					spatial::DecomposeWorldTransform(WorldMatrix(world, entity.parent()) * composed.matrix, composed);
				}
				*transform = composed;
			}
		}
	}
}

std::optional<spatial::Transform> InterpolatedPose(const flecs::entity entity, const double serverTick) {
	const flecs::world world = entity.world();
	if (!ecs::HasSingleton<SessionState>(world) || !ecs::IsRegistered<NoInterpolation>(world)) {
		return std::nullopt;
	}
	const ClientReplication& client = SessionOf(world).replicas;
	const auto* identity = entity.try_get<NetworkIdentity>();
	if (identity == nullptr || !IsInterpolated(world, client, identity->id, entity)) {
		return std::nullopt;
	}
	const Track& track = client.tracks.at(identity->id);
	if (track.samples.empty() || serverTick < track.samples.front().tick) {
		return std::nullopt;
	}
	auto evaluation = Evaluate(world, client, identity->id, entity, track, serverTick);
	if (!evaluation) {
		return std::nullopt;
	}
	evaluation->local.position += Correction(world, track, serverTick);
	return evaluation->local;
}

} // namespace engine::networking
