cmake_minimum_required(VERSION 3.30)
project(game LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Only the Framework's own build gets the test by default; a game that fetches the Framework does not.
option(BUILD_SCENE_EQUIVALENCE_TEST "Build the scene equivalence test application" ${PROJECT_IS_TOP_LEVEL})
# Enable Tracy frame profiler integration. Only meaningful on desktop (no WASM support).
# Activates the Flecs OS API perf hooks, explicit render zones, and the FrameMark.
option(ENABLE_TRACY "Enable Tracy profiler integration" OFF)
# Auto-start JSONL telemetry on launch so stats-telemetry.jsonl is written immediately.
# The in-game checkbox still works; this just flips the initial state.
option(ENABLE_PROFILE_LOGGING "Auto-start JSONL system-stats telemetry on launch" OFF)
# Dear ImGui debug UI (toggle with backtick). OFF compiles ImGui out entirely: Platform::GetDebugUi()
# then returns a no-op DebugUi, so game panel code builds unchanged. Works on desktop and WASM.
option(ENABLE_DEBUG_UI "Build the Dear ImGui debug UI overlay" ON)
# The engine's Jolt debug renderer (bodies drawn through the Platform). OFF compiles it out, so a headless program
# (a server) carries no physics rendering code. Jolt's own JPH_DEBUG_RENDERER stays as vcpkg built it: it changes
# Jolt's class layouts, so it must match the library (src/engine/physics/jolt/jolt_debug_config.hpp).
option(ENABLE_PHYSICS_DEBUG_RENDERER "Build the engine's Jolt physics debug renderer" ON)
# The Flecs REST API (Explorer, tools/flecs-api.js, the flecs MCP tools). OFF defines ENGINE_NO_REST_API, which turns
# engine::ecs::InitializeRemoteAPI into a no-op, so a shipped build opens no debug port. CI's game artifacts build OFF.
option(ENABLE_REST_API "Serve the Flecs REST API from InitializeRemoteAPI" ON)

include(cmake/Tracy.cmake)

include(cmake/Testing.cmake)

include(cmake/GameTarget.cmake)

find_package(Angelscript CONFIG REQUIRED)
find_package(raylib CONFIG REQUIRED)
find_package(glfw3 CONFIG REQUIRED)
find_package(flecs CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
if (ENABLE_DEBUG_UI)
    find_package(imgui CONFIG REQUIRED)
endif ()
find_package(glm CONFIG REQUIRED)
find_package(Stb REQUIRED)
find_package(Jolt CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)

# ── Shared dependency link list ──
set(GAME_LINK_LIBS
    raylib
    glfw
    $<IF:$<TARGET_EXISTS:flecs::flecs>,flecs::flecs,flecs::flecs_static>
    glm::glm-header-only
    nlohmann_json::nlohmann_json
    Angelscript::angelscript
    $<$<BOOL:${ENABLE_DEBUG_UI}>:imgui::imgui>
    Jolt::Jolt
    spdlog::spdlog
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

# ── engine_lib: pure engine infrastructure (no game semantics) ────────────────
file(GLOB_RECURSE ENGINE_SOURCES CONFIGURE_DEPENDS "src/engine/*.cpp")
add_library(engine_lib STATIC ${ENGINE_SOURCES})
target_include_directories(engine_lib PUBLIC src ${STB_INCLUDE_DIRS})
target_compile_definitions(engine_lib PUBLIC ${GAME_COMPILE_DEFS})
target_compile_options(engine_lib PRIVATE ${GAME_COMPILE_OPTS})
target_link_libraries(engine_lib PUBLIC ${GAME_LINK_LIBS})
setup_tracy(engine_lib)
# The stats panel that auto-starts telemetry is compiled into engine_lib, so the switch lives here
# and applies to every Game Target. (Tracy is per-target: setup_game_target calls setup_tracy.)
if (ENABLE_PROFILE_LOGGING)
    target_compile_definitions(engine_lib PRIVATE PROFILE_LOGGING_ENABLED)
    message(STATUS "JSONL profile logging auto-start enabled")
endif ()
# Game Targets link this name, so the same game CMake builds in-tree and against an installed framework.
add_library(game_framework::engine_lib ALIAS engine_lib)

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
