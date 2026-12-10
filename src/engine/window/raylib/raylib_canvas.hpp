#pragma once

#include <raylib.h>

namespace engine::window {

// The Canvas: the fixed-size render texture the RaylibWindow creates at Init and presents, scaled to the window. The
// RaylibRenderer draws each Frame into it. Shared by the two raylib adapters only, so raylib types stay out of every
// other header.
const RenderTexture2D& RaylibCanvas();

} // namespace engine::window
