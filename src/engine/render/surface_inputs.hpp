#pragma once

#include <string_view>

#include <flecs.h>
#include <glm/vec4.hpp>
#include <nlohmann/json_fwd.hpp>

// What a material sets on its surface shader (ADR 0013): its flags and params (SurfaceInputs) and its own textures
// (SurfaceTextureRole pairs), each checked against the shader's manifest entry (the shader Asset's SurfaceInterface).
// C++, the script bindings (SetSurfaceFlag, SetSurfaceParam, SetSurfaceTexture on Entity) and level JSON all go
// through these. A key the entry doesn't declare logs one line naming the material and the key, and is ignored, as is
// every key of a material whose UseShader has no interface (its manifest doesn't list it, already logged).
namespace engine::render {

// Turns the shader's own flag `flag` on or off for `material`. False when it isn't one of the shader's.
bool SetSurfaceFlag(flecs::entity material, std::string_view flag, bool on);

// Gives the shader's param `name` the value `value` for `material`, in the param's type as the shader reads it
// (unused components ignored; a color in 0..1). False when it isn't one of the shader's.
bool SetSurfaceParam(flecs::entity material, std::string_view name, const glm::vec4& value);

// Binds image Asset `texture` as the shader's own texture `name` for `material`; an invalid `texture` unbinds it, and
// the shader reads white. False when it isn't one of the shader's.
bool SetSurfaceTexture(flecs::entity material, std::string_view name, flecs::entity texture);

// Level JSON's "shader" component on a material:
//
//   "shader": {"path": "shaders/grass.wgsl", "flags": ["WIND"], "textures": {"noise": "textures/n.png"},
//              "params": {"wind": 0.5}}
//
// Points the material's UseShader at the shader Asset and re-reads the Asset's SurfaceInterface from its shaders.json
// (so an edited manifest takes effect on the next load), then sets each flag, texture and param as the functions above
// do. A param's value is read as the manifest reads defaults (gfx::ReadParamValue: a color in 0..255); one that
// doesn't fit its type is logged and ignored too.
void LoadShaderComponent(flecs::entity material, const nlohmann::json& j);

} // namespace engine::render
