#pragma once

// gfx's CPU-only device start-up decisions, which both builds compile (gfx.hpp, which needs WebGPU, includes it too):
// which adapter to start on, the sentences shown to a player whose PC can't run the game on a GPU, and when to try to
// get a lost device back.
#include "adapter_choice.hpp"
#include "device_loss_policy.hpp"
#include "gpu_messages.hpp"
