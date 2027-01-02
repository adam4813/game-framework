cmake_minimum_required(VERSION 3.30)

# ── Optional network Transports ──
# Each is a library of its own beside engine_lib (engine_networking_<name>), with an option and a vcpkg feature, all off
# by default. The option adds the feature, so it is the one switch. That has to happen before project(), where vcpkg's
# toolchain installs the manifest. A game that fetches the Framework lists the packages in its own vcpkg.json.
option(ENABLE_NETWORKING_GNS "Build engine_networking_gns, the GameNetworkingSockets Transport (desktop only)" OFF)
if (ENABLE_NETWORKING_GNS)
    list(APPEND VCPKG_MANIFEST_FEATURES networking-gns)
endif ()
option(ENABLE_NETWORKING_WEBRTC "Build engine_networking_webrtc, the WebRTC Transport (desktop only)" OFF)
if (ENABLE_NETWORKING_WEBRTC)
    list(APPEND VCPKG_MANIFEST_FEATURES networking-webrtc)
endif ()

project(game LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Nothing here uses C++ modules. With C++20 or newer, Ninja otherwise scans every source for module imports and
# generates a dyndep file per target before it compiles, which costs minutes on a full CI build.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# Only the Framework's own build gets the test by default; a game that fetches the Framework does not.
option(BUILD_SCENE_EQUIVALENCE_TEST "Build the scene equivalence test application" ${PROJECT_IS_TOP_LEVEL})
# Enable Tracy frame profiler integration. Only meaningful on desktop (no WASM support).
# Activates the Flecs OS API perf hooks, explicit render zones, and the FrameMark.
option(ENABLE_TRACY "Enable Tracy profiler integration" OFF)
# Auto-start JSONL telemetry on launch so stats-telemetry.jsonl is written immediately.
# The in-game checkbox still works; this just flips the initial state.
option(ENABLE_PROFILE_LOGGING "Auto-start JSONL system-stats telemetry on launch" OFF)
# Dear ImGui debug UI (toggle with backtick). OFF compiles ImGui out entirely: debug::GetDebugUi(world)
# is then the null adapter, so game panel code builds unchanged. Works on desktop and WASM.
option(ENABLE_DEBUG_UI "Build the Dear ImGui debug UI overlay" ON)
# The engine's Jolt debug renderer (bodies drawn as RenderFrame lines). OFF compiles it out, so a headless program
# (a server) carries no physics rendering code. Jolt's own JPH_DEBUG_RENDERER stays as vcpkg built it: it changes
# Jolt's class layouts, so it must match the library (src/engine/physics/jolt/jolt_debug_config.hpp).
option(ENABLE_PHYSICS_DEBUG_RENDERER "Build the engine's Jolt physics debug renderer" ON)
# The Flecs REST API (Explorer, tools/flecs-api.js, the flecs MCP tools). OFF defines ENGINE_NO_REST_API, which turns
# engine::InitializeRemoteAPI into a no-op, so a shipped build opens no debug port. CI's game artifacts build OFF.
option(ENABLE_REST_API "Serve the Flecs REST API from InitializeRemoteAPI" ON)
include(cmake/Tracy.cmake)

include(cmake/Testing.cmake)

include(cmake/GameTarget.cmake)

find_package(Angelscript CONFIG REQUIRED)
find_package(flecs CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
if (ENABLE_DEBUG_UI)
    find_package(imgui CONFIG REQUIRED)
endif ()
find_package(glm CONFIG REQUIRED)
find_package(Stb REQUIRED)
find_package(Jolt CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(Threads REQUIRED)
find_package(Dawn CONFIG REQUIRED)
find_package(SDL3 CONFIG REQUIRED)

# ── Dependency link lists ──
# engine_lib is headless (ADR 0015): nothing here may need a window, GPU, ImGui or sound device.
set(ENGINE_LINK_LIBS
    $<IF:$<TARGET_EXISTS:flecs::flecs>,flecs::flecs,flecs::flecs_static>
    glm::glm-header-only
    nlohmann_json::nlohmann_json
    Angelscript::angelscript
    Jolt::Jolt
    spdlog::spdlog
    Threads::Threads
)

# What engine_presentation adds to engine_lib.
set(PRESENTATION_LINK_LIBS
    $<$<BOOL:${ENABLE_DEBUG_UI}>:imgui::imgui>
    # miniaudio (header-only) streams on a thread and loads the system's audio library at run time
    Threads::Threads
    ${CMAKE_DL_LIBS}
    # WebGPU (Dawn, or emdawnwebgpu on the web; ADR 0011) and the window. The engine includes webgpu.h / webgpu_cpp.h
    # only, never dawn/native/*.
    dawn::webgpu_dawn
    SDL3::SDL3
    # gfx asks Dawn for WARP by the LUID DXGI gives it (the software mode on a PC with no GPU).
    $<$<BOOL:${WIN32}>:dxgi>
    $<$<BOOL:${WIN32}>:dxguid>
)

set(GAME_COMPILE_DEFS
    GLM_ENABLE_EXPERIMENTAL
    GLM_GTC_INLINE_NAMESPACE
    GLM_EXT_INLINE_NAMESPACE
    GLM_GTX_INLINE_NAMESPACE
    # A component type must be registered (world.component<T>()) before use; an unregistered one
    # asserts at first use and names the type. https://www.flecs.dev/flecs/EntitiesComponents.html#registration
    FLECS_CPP_NO_AUTO_REGISTRATION
    # That check is an ecs_assert, compiled out under NDEBUG. Test builds keep Flecs' header asserts so the
    # Release test suite (what CI and the verify steps run) catches a missed registration; shipping builds don't.
    $<$<BOOL:${BUILD_TESTING}>:FLECS_KEEP_ASSERT>
    $<$<BOOL:${ENABLE_DEBUG_UI}>:ENGINE_DEBUG_UI>
    $<$<NOT:$<BOOL:${ENABLE_PHYSICS_DEBUG_RENDERER}>>:ENGINE_NO_PHYSICS_DEBUG_RENDERER>
    $<$<NOT:$<BOOL:${ENABLE_REST_API}>>:ENGINE_NO_REST_API>
)

set(GAME_COMPILE_OPTS
    $<$<AND:$<COMPILE_LANG_AND_ID:CXX,MSVC>,$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>>:/Zi>
    $<$<AND:$<NOT:$<COMPILE_LANG_AND_ID:CXX,MSVC>>,$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>>:-g>
    $<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/permissive-;/W4;/w14322>
    $<$<CXX_COMPILER_ID:Clang>:-Wall;-Wpedantic;-Werror=return-type>
)

# ── engine_lib: pure engine infrastructure (no game semantics), headless ──────
file(GLOB_RECURSE ENGINE_SOURCES CONFIGURE_DEPENDS "src/engine/*.cpp")
# A folder under networking/ is a Transport adapter, a library of its own (engine_add_network_transport below).
list(FILTER ENGINE_SOURCES EXCLUDE REGEX "/src/engine/networking/[^/]+/")
# engine_presentation's sources (ADR 0015), taken out of engine_lib's. gfx/shaders stays in engine_lib: assets and render
# data include it.
file(GLOB_RECURSE PRESENTATION_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/audio/miniaudio/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/debug/imgui/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/gfx/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/render/webgpu/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/window/sdl/*.cpp"
)
list(FILTER PRESENTATION_SOURCES EXCLUDE REGEX "/src/engine/gfx/shaders/")
list(APPEND PRESENTATION_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/app/run_app.cpp")
list(REMOVE_ITEM ENGINE_SOURCES ${PRESENTATION_SOURCES})
# The engine's own font, built into the binary so every world measures text whatever its asset directory holds
# (font::EngineFontFile). Regenerated when the font file changes.
set(ENGINE_FONT_FILE "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/font/data/Inter-Latin1.ttf")
set(ENGINE_FONT_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/generated/engine_font_file.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ENGINE_FONT_FILE}")
file(READ "${ENGINE_FONT_FILE}" ENGINE_FONT_HEX HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," ENGINE_FONT_BYTES "${ENGINE_FONT_HEX}")
string(REGEX REPLACE "(0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,0x..,)" "\\1\n"
    ENGINE_FONT_BYTES "${ENGINE_FONT_BYTES}")
file(CONFIGURE OUTPUT "${ENGINE_FONT_SOURCE}" @ONLY CONTENT [=[
// Generated by CMakeLists.txt from src/engine/font/data/Inter-Latin1.ttf. Do not edit.
#include "engine/font/font_module.hpp"

namespace engine::font {
namespace {
constexpr uint8_t kEngineFontFile[] = {
@ENGINE_FONT_BYTES@
};
} // namespace

std::span<const uint8_t> EngineFontFile() { return kEngineFontFile; }
} // namespace engine::font
]=])
list(APPEND ENGINE_SOURCES "${ENGINE_FONT_SOURCE}")
add_library(engine_lib STATIC ${ENGINE_SOURCES})
target_include_directories(engine_lib PUBLIC src ${STB_INCLUDE_DIRS})
target_compile_definitions(engine_lib PUBLIC ${GAME_COMPILE_DEFS})
target_compile_options(engine_lib PRIVATE ${GAME_COMPILE_OPTS})
# Headers nearly every engine source and test includes. The unit tests reuse this PCH (add_engine_test) rather than
# build their own, since each test is a single .cpp.
target_precompile_headers(engine_lib PRIVATE
    <flecs.h>
    <glm/glm.hpp>
    <nlohmann/json.hpp>
    <spdlog/spdlog.h>
    <algorithm>
    <functional>
    <memory>
    <optional>
    <string>
    <string_view>
    <unordered_map>
    <vector>
)
target_link_libraries(engine_lib PUBLIC ${ENGINE_LINK_LIBS})
setup_tracy(engine_lib)
# The stats panel that auto-starts telemetry is compiled into engine_lib, so the switch lives here
# and applies to every Game Target. (Tracy is per-target: setup_game_target calls setup_tracy.)
if (ENABLE_PROFILE_LOGGING)
    target_compile_definitions(engine_lib PRIVATE PROFILE_LOGGING_ENABLED)
    message(STATUS "JSONL profile logging auto-start enabled")
endif ()
# Game Targets link this name, so the same game CMake builds in-tree and against an installed framework.
add_library(game_framework::engine_lib ALIAS engine_lib)

# ── engine_presentation: the window, GPU, ImGui and sound device, and RunApp ──
add_library(engine_presentation STATIC ${PRESENTATION_SOURCES})
target_compile_options(engine_presentation PRIVATE ${GAME_COMPILE_OPTS})
target_precompile_headers(engine_presentation REUSE_FROM engine_lib)
target_link_libraries(engine_presentation PUBLIC engine_lib ${PRESENTATION_LINK_LIBS})
setup_tracy(engine_presentation)
add_library(game_framework::engine_presentation ALIAS engine_presentation)

# ── engine_networking_<name>: the network Transports, each beside engine_lib for whatever links it ──
# engine_add_network_transport(<name> <library>...): the sources in src/engine/networking/<name>/, headless, linking the
# third-party libraries privately so no game sees their headers.
function(engine_add_network_transport name)
    set(target engine_networking_${name})
    file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/engine/networking/${name}/*.cpp")
    add_library(${target} STATIC ${sources})
    target_compile_options(${target} PRIVATE ${GAME_COMPILE_OPTS})
    target_link_libraries(${target} PUBLIC engine_lib PRIVATE ${ARGN})
    setup_tracy(${target})
    add_library(game_framework::${target} ALIAS ${target})
endfunction()

if (ENABLE_NETWORKING_GNS AND NOT EMSCRIPTEN)
    find_package(GameNetworkingSockets CONFIG REQUIRED)
    # The DLL needs nothing of its own dependencies at link time, and the exported list passes on Abseil's MSVC-only
    # linker flag, which clang++ refuses.
    if (WIN32)
        get_target_property(gns_type GameNetworkingSockets::GameNetworkingSockets TYPE)
        if (gns_type STREQUAL "SHARED_LIBRARY")
            set_target_properties(GameNetworkingSockets::GameNetworkingSockets PROPERTIES
                INTERFACE_LINK_LIBRARIES "ws2_32;crypt32;winmm;iphlpapi")
        endif ()
    endif ()
    engine_add_network_transport(gns
        $<IF:$<TARGET_EXISTS:GameNetworkingSockets::shared>,GameNetworkingSockets::shared,GameNetworkingSockets::static>
        $<$<BOOL:${WIN32}>:ws2_32>
    )
endif ()
if (ENABLE_NETWORKING_WEBRTC AND NOT EMSCRIPTEN)
    # Linked statically (vcpkg-ports/libdatachannel says why).
    find_package(LibDataChannel CONFIG REQUIRED)
    engine_add_network_transport(webrtc LibDataChannel::LibDataChannel)
endif ()

# ── engine_networking_testing: the public test library for networked games (its README says how to link it) ──
# Built only when something links it.
add_library(engine_networking_testing STATIC EXCLUDE_FROM_ALL src/engine_testing/networking/network_test_worlds.cpp)
target_compile_options(engine_networking_testing PRIVATE ${GAME_COMPILE_OPTS})
target_precompile_headers(engine_networking_testing REUSE_FROM engine_lib)
target_link_libraries(engine_networking_testing PUBLIC engine_lib)
add_library(game_framework::networking_testing ALIAS engine_networking_testing)

# ── scene equivalence test ────────────────────────────────────────────────────
# It needs GoogleTest (cmake/Testing.cmake), which only a BUILD_TESTING configure finds.
if (BUILD_SCENE_EQUIVALENCE_TEST AND BUILD_TESTING AND NOT EMSCRIPTEN)
    add_subdirectory(tests/scene_equivalence)
endif ()

# ── WASM link check (CI's engine workflow builds this instead of every game) ──
if (EMSCRIPTEN AND PROJECT_IS_TOP_LEVEL)
    add_subdirectory(tests/wasm_link)
endif ()

# ── engine unit tests ──
if (BUILD_TESTING AND CMAKE_PROJECT_NAME STREQUAL PROJECT_NAME)
    add_subdirectory(tests/unit)
endif ()

# ── sample Server: what setup_server_target and RunHeadless promise ──
# Configured for the web too, where setup_server_target leaves the program out of the build.
if (PROJECT_IS_TOP_LEVEL AND (BUILD_TESTING OR EMSCRIPTEN))
    add_subdirectory(tests/sample_server)
endif ()

# ── image tests: goldens and Sandbox smoke tests on a software adapter, desktop and web ──
# Built for the web too, with no BUILD_TESTING there: CI's wasm leg runs it in headless Chrome.
if (PROJECT_IS_TOP_LEVEL AND (BUILD_TESTING OR EMSCRIPTEN)
    AND NOT EXISTS "${CMAKE_SOURCE_DIR}/games/sandbox/OUT_OF_BUILD.md")
    add_subdirectory(tests/render_images)
endif ()

# ── Game Targets (ADR-0006) ──────────────────────────────────────────────────
# Every games/<name>/CMakeLists.txt is a Game Target; adding one needs no edit here.
# A game folder holding OUT_OF_BUILD.md is left out (the file says why); deleting the file puts the game back. The
# markers are globbed too, so adding or removing one reconfigures. CI drops the same games (changed-targets.sh).
file(GLOB GAME_CMAKE_FILES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/games/*/CMakeLists.txt")
file(GLOB GAME_OUT_OF_BUILD_MARKERS CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/games/*/OUT_OF_BUILD.md")
foreach (game_cmake IN LISTS GAME_CMAKE_FILES)
    get_filename_component(game_dir "${game_cmake}" DIRECTORY)
    if (EXISTS "${game_dir}/OUT_OF_BUILD.md")
        get_filename_component(game_name "${game_dir}" NAME)
        message(STATUS "Game Target ${game_name} is out of the build: games/${game_name}/OUT_OF_BUILD.md")
        continue()
    endif ()
    add_subdirectory("${game_dir}")
endforeach ()
