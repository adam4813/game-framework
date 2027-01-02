#include "movement.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numbers>
#include <optional>

#include <glm/gtc/quaternion.hpp>

#include "engine/ecs/registration.hpp"
#include "engine/spatial/spatial.hpp"

namespace engine::networking {

namespace {

// The first part is [header u8][parent's Network Id u32, for Child][position][three of the quaternion, if it has a pose].
// The header is the Place in its low two bits, then whether there is a pose, then which component of the quaternion was
// left out, and in the top three bits the teleport count.
constexpr std::uint32_t kHasPose = 1U << 2U;
constexpr std::uint32_t kLargestShift = 3;
constexpr std::uint32_t kTeleportShift = 5;
constexpr std::size_t kPoseSize = 3 * sizeof(float) + 3 * sizeof(std::int16_t);
constexpr std::size_t kScaleSize = 3 * sizeof(float);
// None of the three smallest components of a unit quaternion is beyond 1/sqrt(2).
constexpr float kQuatScale = 32767.0F * std::numbers::sqrt2_v<float>;

// Little-endian, whatever the machine is.
void Append(std::vector<std::byte>& out, std::uint64_t bits, const std::size_t width) {
	for (std::size_t i = 0; i < width; ++i) {
		out.push_back(static_cast<std::byte>(bits >> (8 * i)));
	}
}

std::uint32_t Read(const std::span<const std::byte> bytes, const std::size_t at, const std::size_t width) {
	std::uint32_t bits = 0;
	for (std::size_t i = 0; i < width; ++i) {
		bits |= static_cast<std::uint32_t>(bytes[at + i]) << (8 * i);
	}
	return bits;
}

void AppendVec3(std::vector<std::byte>& out, const glm::vec3& value) {
	for (int i = 0; i < 3; ++i) {
		std::uint32_t bits = 0;
		std::memcpy(&bits, &value[i], sizeof(bits));
		Append(out, bits, sizeof(bits));
	}
}

glm::vec3 ReadVec3(const std::span<const std::byte> bytes) {
	glm::vec3 value{};
	for (int i = 0; i < 3; ++i) {
		const std::uint32_t bits = Read(bytes, sizeof(float) * i, sizeof(float));
		std::memcpy(&value[i], &bits, sizeof(bits));
	}
	return value;
}

struct Placed {
	Placement placement;
	std::optional<Pose> pose;
	std::uint8_t teleports{0};
};

std::vector<std::byte> EncodePlaced(const Placed& placed) {
	std::array<float, 4> components{0.0F, 0.0F, 0.0F, 1.0F};
	std::size_t largest = 0;
	if (placed.pose) {
		const glm::quat q = glm::normalize(placed.pose->orientation);
		components = {q.x, q.y, q.z, q.w};
		largest = static_cast<std::size_t>(
			std::ranges::max_element(components, {}, [](const float c) { return std::abs(c); }) - components.begin()
		);
	}
	std::vector<std::byte> bytes;
	// The header, a parent and a pose, allocated once: this runs for every entity each send.
	bytes.reserve(23);
	const auto header = static_cast<std::uint32_t>(placed.placement.place)
						| (placed.pose ? kHasPose | static_cast<std::uint32_t>(largest) << kLargestShift : 0U)
						| static_cast<std::uint32_t>(placed.teleports % kTeleportCounts) << kTeleportShift;
	Append(bytes, header, 1);
	if (placed.placement.place == Place::Child) {
		Append(bytes, static_cast<std::uint32_t>(placed.placement.parent), sizeof(std::uint32_t));
	}
	if (!placed.pose) {
		return bytes;
	}
	AppendVec3(bytes, placed.pose->position);
	// q and -q are one rotation, so the component left out is always taken as positive.
	const float sign = components[largest] < 0.0F ? -1.0F : 1.0F;
	for (std::size_t i = 0; i < components.size(); ++i) {
		if (i == largest) {
			continue;
		}
		const float scaled = std::clamp(components[i] * sign * kQuatScale, -32767.0F, 32767.0F);
		Append(bytes, static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(scaled))), 2);
	}
	return bytes;
}

// From any bytes at all.
std::optional<Placed> DecodePlaced(const std::span<const std::byte> bytes) {
	if (bytes.empty()) {
		return std::nullopt;
	}
	const std::uint32_t header = Read(bytes, 0, 1);
	const std::uint32_t place = header & 3U;
	const bool hasPose = (header & kHasPose) != 0;
	const std::size_t parent = place == static_cast<std::uint32_t>(Place::Child) ? sizeof(std::uint32_t) : 0;
	if (place > static_cast<std::uint32_t>(Place::World) || bytes.size() != 1 + parent + (hasPose ? kPoseSize : 0)) {
		return std::nullopt;
	}
	Placed placed{
		.placement = {.place = static_cast<Place>(place)},
		.teleports = static_cast<std::uint8_t>(header >> kTeleportShift),
	};
	if (parent != 0) {
		placed.placement.parent = static_cast<NetworkId>(Read(bytes, 1, parent));
		if (placed.placement.parent == NetworkId::None) {
			return std::nullopt;
		}
	}
	if (!hasPose) {
		return placed;
	}
	const std::span<const std::byte> pose = bytes.subspan(1 + parent);
	const std::size_t largest = (header >> kLargestShift) % 4;
	std::array<float, 4> components{};
	std::size_t at = 3 * sizeof(float);
	float rest = 1.0F;
	for (std::size_t i = 0; i < components.size(); ++i) {
		if (i == largest) {
			continue;
		}
		components[i] = static_cast<float>(static_cast<std::int16_t>(Read(pose, at, 2))) / kQuatScale;
		rest -= components[i] * components[i];
		at += 2;
	}
	components[largest] = std::sqrt(std::max(rest, 0.0F));
	placed.pose = Pose{
		.position = ReadVec3(pose),
		.orientation = glm::normalize(glm::quat(components[3], components[0], components[1], components[2])),
	};
	return placed;
}

nlohmann::json JsonArray(const glm::vec3& value) { return {value.x, value.y, value.z}; }

template<std::size_t N>
std::optional<std::array<float, N>> Numbers(const nlohmann::json& object, const char* key) {
	const auto found = object.find(key);
	if (found == object.end() || !found->is_array() || found->size() != N) {
		return std::nullopt;
	}
	std::array<float, N> numbers{};
	for (std::size_t i = 0; i < N; ++i) {
		// JSON has no number for NaN or infinity, and writes null.
		if (!(*found)[i].is_number() && !(*found)[i].is_null()) {
			return std::nullopt;
		}
		numbers[i] =
			(*found)[i].is_null() ? std::numeric_limits<float>::quiet_NaN() : (*found)[i].template get<float>();
	}
	return numbers;
}

bool Owned(const flecs::world& world, const flecs::entity entity) {
	return ecs::IsRegistered<spatial::WorldTransformOwned>(world) && entity.has<spatial::WorldTransformOwned>();
}

glm::mat4 MatrixOf(spatial::WorldTransform transform) {
	transform.ComputeMatrix();
	return transform.matrix;
}

glm::mat4 MatrixOf(const spatial::Transform& transform) {
	spatial::WorldTransform composed;
	spatial::ComposeWorldTransform(transform, nullptr, composed);
	return composed.matrix;
}

// The position, orientation and scale in `matrix`, as the engine's hierarchy takes them out of one.
spatial::WorldTransform Decompose(const glm::mat4& matrix) {
	spatial::WorldTransform composed;
	spatial::DecomposeWorldTransform(matrix, composed);
	return composed;
}

// `matrix`, which is in the world, as seen from under `parent`. Itself where the parent squashes an axis flat.
spatial::WorldTransform Under(const flecs::world& world, const flecs::entity parent, const glm::mat4& matrix) {
	const glm::mat4 above = WorldMatrix(world, parent);
	return Decompose(glm::determinant(above) == 0.0F ? matrix : glm::inverse(above) * matrix);
}

} // namespace

std::optional<spatial::Transform> LocalTransform(const flecs::world& world, const flecs::entity entity) {
	if (Owned(world, entity)) {
		const auto* held = entity.try_get<spatial::WorldTransform>();
		if (held == nullptr) {
			return std::nullopt;
		}
		const flecs::entity parent = entity.parent();
		if (!parent) {
			return spatial::Transform{
				.position = held->position,
				.rotation = spatial::QuatToEuler(held->orientation),
				.scale = held->scale,
			};
		}
		const spatial::WorldTransform local = Under(world, parent, MatrixOf(*held));
		return spatial::Transform{
			.position = local.position,
			.rotation = spatial::QuatToEuler(local.orientation),
			.scale = local.scale,
		};
	}
	const auto* held = entity.try_get<spatial::Transform>();
	return held == nullptr ? std::nullopt : std::optional{*held};
}

void WriteLocal(
	const flecs::world& world,
	const flecs::world& stage,
	const flecs::entity entity,
	const flecs::entity parent,
	const spatial::Transform& local
) {
	const bool owned = Owned(world, entity);
	// A body under a parent keeps its Transform too, which the engine composes it from when the parent's is set.
	if (!owned || (parent && entity.has<spatial::Transform>())) {
		stage.entity(entity).set<spatial::Transform>(local);
	}
	if (owned) {
		spatial::WorldTransform transform = Decompose(WorldMatrix(world, parent) * MatrixOf(local));
		stage.entity(entity).set<spatial::WorldTransform>(transform);
	}
}

std::array<PartType, 2> MovementPartTypes() {
	PartType pose{.name = "movement"};
	pose.valid = [](const flecs::world&, const std::span<const std::byte> bytes) {
		return DecodePlaced(bytes).has_value();
	};
	pose.toJson = [](const flecs::world&, const std::span<const std::byte> bytes) -> nlohmann::json {
		const std::optional<Placed> placed = DecodePlaced(bytes);
		nlohmann::json json = nlohmann::json::object();
		if (!placed) {
			return json;
		}
		if (placed->placement.place == Place::Child) {
			json["parent"] = static_cast<std::uint32_t>(placed->placement.parent);
		}
		else if (placed->placement.place == Place::World) {
			json["world"] = true;
		}
		if (placed->teleports != 0) {
			json["teleports"] = placed->teleports;
		}
		if (const auto& value = placed->pose) {
			json["position"] = JsonArray(value->position);
			json["orientation"] = {
				value->orientation.x,
				value->orientation.y,
				value->orientation.z,
				value->orientation.w,
			};
		}
		return json;
	};
	pose.fromJson = [](const flecs::world&, const nlohmann::json& json) -> std::optional<std::vector<std::byte>> {
		if (!json.is_object()) {
			return std::nullopt;
		}
		Placed placed;
		if (const auto parent = json.find("parent"); parent != json.end()) {
			if (!parent->is_number_unsigned()
				|| parent->get<std::uint64_t>() == 0
				|| parent->get<std::uint64_t>() > std::numeric_limits<std::uint32_t>::max()) {
				return std::nullopt;
			}
			placed.placement = {.place = Place::Child, .parent = static_cast<NetworkId>(parent->get<std::uint32_t>())};
		}
		else if (json.contains("world")) {
			placed.placement.place = Place::World;
		}
		if (const auto count = json.find("teleports"); count != json.end()) {
			if (!count->is_number_unsigned() || count->get<std::uint64_t>() >= kTeleportCounts) {
				return std::nullopt;
			}
			placed.teleports = count->get<std::uint8_t>();
		}
		if (json.contains("position") || json.contains("orientation")) {
			const auto position = Numbers<3>(json, "position");
			const auto q = Numbers<4>(json, "orientation");
			if (!position || !q) {
				return std::nullopt;
			}
			placed.pose = Pose{
				.position = {(*position)[0], (*position)[1], (*position)[2]},
				.orientation = glm::quat((*q)[3], (*q)[0], (*q)[1], (*q)[2]),
			};
		}
		return EncodePlaced(placed);
	};

	PartType scale{.name = "scale", .fixedSize = kScaleSize};
	scale.toJson = [](const flecs::world&, const std::span<const std::byte> bytes) -> nlohmann::json {
		return {{"scale", JsonArray(ReadVec3(bytes))}};
	};
	scale.fromJson = [](const flecs::world&, const nlohmann::json& json) -> std::optional<std::vector<std::byte>> {
		const auto value = Numbers<3>(json, "scale");
		if (!value) {
			return std::nullopt;
		}
		std::vector<std::byte> bytes;
		AppendVec3(bytes, {(*value)[0], (*value)[1], (*value)[2]});
		return bytes;
	};
	return {std::move(pose), std::move(scale)};
}

void CaptureMovement(
	const flecs::world& world,
	const flecs::entity entity,
	const Placement& placement,
	const bool moved,
	Parts& parts
) {
	Placed placed{.placement = placement};
	std::optional<glm::vec3> scale;
	if (ecs::IsRegistered<spatial::Transform>(world) && !entity.has<NoMovementReplication>()) {
		const bool owned = Owned(world, entity);
		const flecs::entity parent = entity.parent();
		// Out in the world, and under a parent, a body is read from its WorldTransform, which is in the world, and
		// everything else composed.
		if (placement.place == Place::World && parent) {
			const bool has = owned ? entity.has<spatial::WorldTransform>() : entity.has<spatial::Transform>();
			if (has) {
				const spatial::WorldTransform transform = Decompose(WorldMatrix(world, entity));
				placed.pose = Pose{.position = transform.position, .orientation = transform.orientation};
				scale = transform.scale;
			}
		}
		else if (owned) {
			if (const auto* transform = entity.try_get<spatial::WorldTransform>()) {
				const spatial::WorldTransform local = parent ? Under(world, parent, MatrixOf(*transform)) : *transform;
				placed.pose = Pose{.position = local.position, .orientation = local.orientation};
				scale = local.scale;
			}
		}
		else if (const auto* transform = entity.try_get<spatial::Transform>()) {
			placed.pose =
				Pose{.position = transform->position, .orientation = spatial::EulerToQuat(transform->rotation)};
			scale = transform->scale;
		}
	}
	if (ecs::IsRegistered<TeleportCount>(world)) {
		if (const auto* teleports = entity.try_get<TeleportCount>()) {
			placed.teleports = teleports->count;
		}
	}
	if (!placed.pose && !moved) {
		return;
	}
	parts.push_back({.type = kPosePart, .bytes = EncodePlaced(placed)});
	if (scale) {
		Part scaled{.type = kScalePart};
		AppendVec3(scaled.bytes, *scale);
		parts.push_back(std::move(scaled));
	}
}

std::optional<Movement> MovementIn(const Parts& parts) {
	std::optional<Movement> movement;
	for (const Part& part : parts) {
		if (part.type == kPosePart) {
			if (const std::optional<Placed> placed = DecodePlaced(part.bytes)) {
				movement.emplace(
					Movement{
						.placement = placed->placement,
						.pose = placed->pose,
						.teleports = placed->teleports,
					}
				);
			}
		}
		else if (part.type == kScalePart && part.bytes.size() == kScaleSize && movement) {
			movement->scale = ReadVec3(part.bytes);
		}
	}
	return movement;
}

std::optional<Placement> PlacementIn(const Parts& parts) {
	const auto found = std::ranges::find(parts, kPosePart, &Part::type);
	if (found == parts.end()) {
		return std::nullopt;
	}
	const std::optional<Placed> placed = DecodePlaced(found->bytes);
	return placed ? std::optional{placed->placement} : std::nullopt;
}

glm::mat4 WorldMatrix(const flecs::world& world, const flecs::entity entity) {
	if (!entity || !ecs::IsRegistered<spatial::Transform>(world)) {
		return glm::mat4{1.0F};
	}
	const auto* held = entity.try_get<spatial::WorldTransform>();
	if (held != nullptr && Owned(world, entity)) {
		return MatrixOf(*held);
	}
	if (const auto* local = entity.try_get<spatial::Transform>()) {
		return WorldMatrix(world, entity.parent()) * MatrixOf(*local);
	}
	return held != nullptr ? MatrixOf(*held) : WorldMatrix(world, entity.parent());
}

void WriteMovement(
	const flecs::world& world,
	const flecs::world& stage,
	const flecs::entity_t entity,
	const Parts& parts
) {
	std::optional<Pose> pose;
	std::optional<glm::vec3> scale;
	for (const Part& part : parts) {
		if (part.type == kPosePart) {
			if (const std::optional<Placed> placed = DecodePlaced(part.bytes)) {
				pose = placed->pose;
			}
		}
		else if (part.type == kScalePart && part.bytes.size() == kScaleSize) {
			scale = ReadVec3(part.bytes);
		}
	}
	if ((!pose && !scale) || !ecs::IsRegistered<spatial::Transform>(world)) {
		return;
	}
	const flecs::entity current = world.entity(entity);
	const flecs::entity parent = current.parent();
	// One set for both, and a set rather than a write in place: physics moves a body when its WorldTransform is set.
	if (Owned(world, current) && !parent) {
		const auto* held = current.try_get<spatial::WorldTransform>();
		spatial::WorldTransform transform = held == nullptr ? spatial::WorldTransform{} : *held;
		if (pose) {
			transform.position = pose->position;
			transform.orientation = pose->orientation;
		}
		if (scale) {
			transform.scale = *scale;
		}
		transform.ComputeMatrix();
		stage.entity(entity).set<spatial::WorldTransform>(transform);
		return;
	}
	spatial::Transform local = LocalTransform(world, current).value_or(spatial::Transform{});
	if (pose) {
		local.position = pose->position;
		local.rotation = spatial::QuatToEuler(pose->orientation);
	}
	if (scale) {
		local.scale = *scale;
	}
	WriteLocal(world, stage, current, parent, local);
}

void ComposeUnderParent(const flecs::world& world, const flecs::world& stage, const flecs::entity_t entity) {
	const flecs::entity current = world.entity(entity);
	const auto* local = current.try_get<spatial::Transform>();
	const auto* held = current.try_get<spatial::WorldTransform>();
	if (local == nullptr || held == nullptr) {
		return;
	}
	const spatial::WorldTransform composed = Decompose(WorldMatrix(world, current.parent()) * MatrixOf(*local));
	if (composed.position != held->position || composed.orientation != held->orientation) {
		stage.entity(entity).set<spatial::WorldTransform>(composed);
	}
}

void SetParent(
	const flecs::world& world,
	const flecs::world& stage,
	const flecs::entity_t entity,
	const flecs::entity_t parent,
	DisplacedNames& names
) {
	const flecs::entity current = world.entity(entity);
	if (current.parent().id() == parent) {
		return;
	}
	const auto displaced = names.find(entity);
	const std::string name = displaced != names.end() ? displaced->second : std::string{current.name().c_str()};
	bool taken = false;
	if (!name.empty()) {
		const flecs::entity other =
			parent != 0 ? world.entity(parent).lookup(name.c_str()) : world.lookup(name.c_str(), "::", "::", false);
		taken = other && other.id() != entity;
	}
	// Off before the move, and back after it.
	if (taken) {
		names[entity] = name;
		stage.entity(entity).set_name(nullptr);
	}
	if (parent != 0) {
		stage.entity(entity).child_of(parent);
	}
	else {
		stage.entity(entity).remove(flecs::ChildOf, flecs::Wildcard);
	}
	if (!taken && displaced != names.end()) {
		stage.entity(entity).set_name(name.c_str());
		names.erase(displaced);
	}
}

void ReparentInPlace(
	const flecs::world& world,
	const flecs::world& stage,
	const flecs::entity_t entity,
	const flecs::entity_t parent,
	DisplacedNames& names
) {
	const flecs::entity current = world.entity(entity);
	const flecs::entity above = parent != 0 ? world.entity(parent) : flecs::entity{};
	const bool placed = ecs::IsRegistered<spatial::Transform>(world)
						&& (current.has<spatial::Transform>() || current.has<spatial::WorldTransform>());
	const glm::mat4 matrix = placed ? WorldMatrix(world, current) : glm::mat4{1.0F};
	SetParent(world, stage, entity, parent, names);
	if (!placed) {
		return;
	}
	const spatial::WorldTransform local = Under(world, above, matrix);
	WriteLocal(
		world,
		stage,
		current,
		above,
		{.position = local.position, .rotation = spatial::QuatToEuler(local.orientation), .scale = local.scale}
	);
}

} // namespace engine::networking
