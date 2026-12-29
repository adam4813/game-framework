#pragma once

#include <flecs.h>

namespace engine::scripting {

// Exposes the core module's types (the math types and Rgba, with their constructors and the Vec3_* constants, and Blackboard) to
// scripts. The scripting module does this rather than core, which every module builds on and which so depends on none
// but ecs. Call once, after CoreModule has reflected them; ScriptingModule does.
void RegisterCoreTypesForScripts(const flecs::world& world);

} // namespace engine::scripting
