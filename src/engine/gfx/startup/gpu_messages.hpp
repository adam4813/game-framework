#pragma once

#include <string>
#include <string_view>

namespace engine::gfx {

// The sentences a player sees when their PC can't run the game on a GPU, or its GPU stopped working, from render phase
// 2's strings table (#149, section 9). This is the one place C++ keeps them; the web shell's own are at the top of
// tools/wasm_webgpu.js, and the two say the same where both apply. `reason` is what Dawn or the start-up said, for a
// player to pass on.

// The message box's buttons when only a software adapter was found: Quit is the default and Escape's. The table's
// "Run anyway (slow)" doesn't fit SDL's fixed-width Windows buttons, and the sentence above them already says slow.
inline constexpr std::string_view kRunAnywayButton = "Run anyway";
inline constexpr std::string_view kQuitButton = "Quit";

// The graphics API the desktop build needs, as a player knows it: "Direct3D 12" on Windows, "Vulkan" on Linux,
// "Metal" on macOS.
[[nodiscard]] std::string_view GpuApiName();

// Offers the software adapter: "This computer has no GPU that supports Direct3D 12 (reason). The game can run on the CPU
// instead, but it will be slow."
[[nodiscard]] std::string NoHardwareAdapterMessage(std::string_view reason);

// No adapter the game can run on, software included: "This game needs a GPU with Direct3D 12. (reason)"
[[nodiscard]] std::string NoAdapterMessage(std::string_view reason);

// The GPU device was lost and couldn't be got back (DeviceLossPolicy gave up), on the desktop's error box:
// "Graphics stopped working. (reason)"
[[nodiscard]] std::string RecoveryFailedMessage(std::string_view reason);

// The same on the web, which the shell shows in place of the game: the reason went to the console.
inline constexpr std::string_view kWebRecoveryFailedMessage = "Graphics stopped working. Reload the page to try again.";

} // namespace engine::gfx
