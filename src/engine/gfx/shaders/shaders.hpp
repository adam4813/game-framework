#pragma once

// gfx's CPU-only half, the index both builds include (gfx.hpp, which needs WebGPU, includes it too): shader source with
// its line map, the shader manifest and its variants, a surface pipeline's key, and a surface shader's composed source.
#include "shader_manifest.hpp"
#include "shader_source.hpp"
#include "surface_pipeline_key.hpp"
#include "surface_source.hpp"
