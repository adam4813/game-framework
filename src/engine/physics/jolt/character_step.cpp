#include "character_step.hpp"

#include "engine/fixed_step/fixed_step.hpp"
#include "jolt_backend.hpp"

namespace engine::physics {

CharacterStepInput
MakeCharacterStepInput(const CharacterMove* move, const Gravity* gravity, const glm::vec3& world_gravity) {
	return {
		.move_velocity = move ? move->velocity : glm::vec3{0.0F},
		.gravity = gravity ? gravity->acceleration : world_gravity,
		.jump_speed = move ? move->jump_speed : 0.0F
	};
}

void ConsumeJumpRequest(CharacterMove* const move) {
	// In place, without modified<>: the request is spent whether or not the character could jump.
	if (move && move->jump_speed != 0.0F) move->jump_speed = 0.0F;
}

void WriteCharacterBack(
	JoltBackend& backend,
	const flecs::entity_t entity,
	spatial::Transform& local,
	CharacterState& state
) {
	if (!backend.HasCharacter(entity)) return;
	const CharacterSyncResult result = backend.GetCharacterSyncResult(entity);
	local.position = result.position;
	backend.SetCharacterWrittenPosition(entity, result.position);
	state = {
		.grounded = result.grounded,
		.ground_entity = result.ground_entity,
		.ground_normal = result.ground_normal,
		.velocity = result.velocity
	};
}

namespace {

// WriteCharacterBack onto the entity's own components, when it has both.
void WriteBackToComponents(JoltBackend& backend, const flecs::entity character) {
	auto* local = character.try_get_mut<spatial::Transform>();
	auto* state = character.try_get_mut<CharacterState>();
	if (local && state) {
		WriteCharacterBack(backend, character.id(), *local, *state);
	}
}

} // namespace

void RestoreCharacter(const flecs::entity character, const glm::vec3& position, const glm::vec3& velocity) {
	auto& backend = character.world().get_mut<JoltBackend>();
	if (!backend.HasCharacter(character.id())) return;

	backend.SetCharacterPosition(character.id(), position);
	backend.SetCharacterVelocity(character.id(), velocity);
	backend.RefreshCharacterContacts(character.id());
	WriteBackToComponents(backend, character);
}

void StepCharacterTick(const flecs::entity character) {
	const flecs::world world = character.world();
	auto& backend = world.get_mut<JoltBackend>();
	if (!backend.HasCharacter(character.id())) return;

	// The dt RunTick gives PhysicsStep. No fallback: a world without the fixed step must fail here as it does there.
	const float dt = world.get<fixed_step::FixedStepConfig>().TickDeltaTime();
	const glm::vec3 world_gravity = world.get<PhysicsWorldConfig>().gravity;
	// Replay moves no other body: a push can't be undone, so the replayed step only moves the character.
	CharacterStepInput input =
		MakeCharacterStepInput(character.try_get<CharacterMove>(), character.try_get<Gravity>(), world_gravity);
	input.push_bodies = false;
	backend.StepCharacter(character.id(), dt, input);
	ConsumeJumpRequest(character.try_get_mut<CharacterMove>());
	WriteBackToComponents(backend, character);
}

} // namespace engine::physics
