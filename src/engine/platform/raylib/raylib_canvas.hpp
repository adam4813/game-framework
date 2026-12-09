#pragma once

#include <raylib.h>

namespace engine::platform {

// The Canvas: the fixed-size render texture the RaylibBackend creates at Init and presents in EndFrame, scaled to the
// window. The RaylibRenderer draws each Frame into it. Shared by the two raylib adapters only, so raylib types stay
// out of every other header.
const RenderTexture2D& RaylibCanvas();

} // namespace engine::platform
