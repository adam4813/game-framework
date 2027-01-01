# Sandbox Game Target (ADR-0006): engine demonstration scenes used for engine feature development. Everything except
# main.cpp goes into sandbox_lib so the executable and its tests link the same code.
project(sandbox VERSION 0.1.0 LANGUAGES CXX)

# Built from the framework root this target already exists; a standalone checkout finds the installed package.
if (NOT TARGET game_framework::engine_lib)
    find_package(game_framework CONFIG REQUIRED)
endif ()

file(GLOB_RECURSE SANDBOX_SOURCES CONFIGURE_DEPENDS "src/*.cpp")
list(REMOVE_ITEM SANDBOX_SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp")

add_library(sandbox_lib STATIC ${SANDBOX_SOURCES})
target_include_directories(sandbox_lib PUBLIC src)
target_compile_options(sandbox_lib PRIVATE ${GAME_COMPILE_OPTS})
target_link_libraries(sandbox_lib PUBLIC game_framework::engine_lib)

add_executable(sandbox src/main.cpp)
target_link_libraries(sandbox PRIVATE sandbox_lib)
setup_game_target(sandbox)

if (BUILD_TESTING AND NOT EMSCRIPTEN)
    add_subdirectory(tests)
endif ()
