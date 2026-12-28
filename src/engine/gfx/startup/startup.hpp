#pragma once

// gfx's CPU-only device start-up decisions, which both builds compile (gfx.hpp, which needs WebGPU, includes it too):
// which adapter to start on, and the sentences shown to a player whose PC can't run the game on a GPU.
#include "adapter_choice.hpp"
#include "gpu_messages.hpp"
