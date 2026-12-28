#pragma once

// gfx's CPU-only half, the index both builds include (gfx.hpp, which needs WebGPU, includes it too): shader source with
// its line map, the shader manifest and its variants, and a surface shader's composed source.
#include "shader_manifest.hpp"
#include "shader_source.hpp"
#include "surface_source.hpp"
