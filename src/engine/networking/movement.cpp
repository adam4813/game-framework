#include "movement.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <numbers>
#include <optional>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "engine/ecs/registration.hpp"
#include "engine/spatial/spatial.hpp"

namespace engine::networking {

namespace {

// Position, which component of the quaternion was left out, then the other three.
constexpr std::size_t kPoseSize = 3 * sizeof(float) + 1 + 3 * sizeof(std::int16_t);
constexpr std::size_t kScaleSize = 3 * sizeof(float);
// None of the three smallest components of a unit quaternion is beyond 1/sqrt(2).
constexpr float kQuatScale = 32767.0F * std::numbers::sqrt2_v<float>;

struct Pose {
	glm::vec3 position;
	glm::quat orientation;
};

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

std::vector<std::byte> EncodePose(const Pose& pose) {
	std::vector<std::byte> bytes;
	bytes.reserve(kPoseSize);
	AppendVec3(bytes, pose.position);

	const glm::quat q = glm::normalize(pose.orientation);
	const std::array<float, 4> components{q.x, q.y, q.z, q.w};
	const auto largest = static_cast<std::size_t>(
		std::ranges::max_element(components, {}, [](const float c) { return std::abs(c); }) - components.begin()
	);
	// q and -q are one rotation, so the component left out is always taken as positive.
	const float sign = components[largest] < 0.0F ? -1.0F : 1.0F;
	Append(bytes, largest, 1);
	for (std::size_t i = 0; i < components.size(); ++i) {
		if (i == largest) {
			continue;
		}
		const float scaled = std::clamp(components[i] * sign * kQuatScale, -32767.0F, 32767.0F);
		Append(bytes, static_cast<std::uint16_t>(static_cast<std::int16_t>(std::lround(scaled))), 2);
	}
	return bytes;
}

Pose DecodePose(const std::span<const std::byte> bytes) {
	const std::size_t largest = Read(bytes, 3 * sizeof(float), 1) % 4;
	std::array<float, 4> components{};
	std::size_t at = 3 * sizeof(float) + 1;
	float rest = 1.0F;
	for (std::size_t i = 0; i < components.size(); ++i) {
		if (i == largest) {
			continue;
		}
		components[i] = static_cast<float>(static_cast<std::int16_t>(Read(bytes, at, 2))) / kQuatScale;
		rest -= components[i] * components[i];
		at += 2;
	}
	components[largest] = std::sqrt(std::max(rest, 0.0F));
	return {
		.position = ReadVec3(bytes),
		.orientation = glm::normalize(glm::quat(components[3], components[0], components[1], components[2])),
	};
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

} // namespace

std::array<PartType, 2> MovementPartTypes() {
	PartType pose{.name = "movement", .fixedSize = kPoseSize};
	pose.toJson = [](const flecs::world&, const std::span<const std::byte> bytes) -> nlohmann::json {
		const Pose value = DecodePose(bytes);
		return {
			{"position", JsonArray(value.position)},
			{"orientation", {value.orientation.x, value.orientation.y, value.orientation.z, value.orientation.w}},
		};
	};
	pose.fromJson = [](const flecs::world&, const nlohmann::json& json) -> std::optional<std::vector<std::byte>> {
		const auto position = Numbers<3>(json, "position");
		const auto q = Numbers<4>(json, "orientation");
		if (!position || !q) {
			return std::nullopt;
		}
		return EncodePose({
			.position = {(*position)[0], (*position)[1], (*position)[2]},
			.orientation = glm::quat((*q)[3], (*q)[0], (*q)[1], (*q)[2]),
		});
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

void CaptureMovement(const flecs::world& world, const flecs::entity entity, Parts& parts) {
	if (!ecs::IsRegistered<spatial::Transform>(world) || entity.has<NoMovementReplication>()) {
		return;
	}
	Pose pose{};
	glm::vec3 scale{};
	if (Owned(world, entity)) {
		const auto* transform = entity.try_get<spatial::WorldTransform>();
		if (transform == nullptr) {
			return;
		}
		pose = {.position = transform->position, .orientation = transform->orientation};
		scale = transform->scale;
	}
	else {
		const auto* transform = entity.try_get<spatial::Transform>();
		if (transform == nullptr) {
			return;
		}
		pose = {.position = transform->position, .orientation = spatial::EulerToQuat(transform->rotation)};
		scale = transform->scale;
	}
	parts.push_back({.type = kPosePart, .bytes = EncodePose(pose)});
	Part scaled{.type = kScalePart};
	AppendVec3(scaled.bytes, scale);
	parts.push_back(std::move(scaled));
}

void WriteMovement(
	const flecs::world& world,
	const flecs::world& stage,
	const flecs::entity_t entity,
	const Parts& changed
) {
	std::optional<Pose> pose;
	std::optional<glm::vec3> scale;
	for (const Part& part : changed) {
		if (part.type == kPosePart && part.bytes.size() == kPoseSize) {
			pose = DecodePose(part.bytes);
		}
		else if (part.type == kScalePart && part.bytes.size() == kScaleSize) {
			scale = ReadVec3(part.bytes);
		}
	}
	if ((!pose && !scale) || !ecs::IsRegistered<spatial::Transform>(world)) {
		return;
	}
	const flecs::entity current = world.entity(entity);
	// One set for both, and a set rather than a write in place: physics moves a body when its WorldTransform is set.
	if (Owned(world, current)) {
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
	const auto* held = current.try_get<spatial::Transform>();
	spatial::Transform transform = held == nullptr ? spatial::Transform{} : *held;
	if (pose) {
		transform.position = pose->position;
		transform.rotation = spatial::QuatToEuler(pose->orientation);
	}
	if (scale) {
		transform.scale = *scale;
	}
	stage.entity(entity).set<spatial::Transform>(transform);
}

} // namespace engine::networking
