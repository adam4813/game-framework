# render_image_test: the image tests (README.md). Golden Frames and Sandbox smoke tests drawn by the WebGPU Renderer on a
# software adapter. Its own main reads the image tests' flags (--update-goldens, --adapter=...), so it isn't an
# add_engine_test; it registers with CTest and engine_tests the same way. Sandbox's scene sources are compiled in, and
# setup_game_target layers Sandbox's assets and the tests' own over the root ones beside the exe (in the
# preload bundle on the web).

if (NOT TARGET GTest::gtest)
    find_package(GTest CONFIG REQUIRED)
endif ()

file(GLOB SANDBOX_SCENE_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/games/sandbox/src/game/*.cpp")

add_executable(render_image_test
    render_image_test.cpp
    exact_color_test.cpp
    local_shadow_test.cpp
    environment_image_test.cpp
    bloom_test.cpp
    depth_prepass_test.cpp
    sandbox_smoke_test.cpp
    golden_frames.cpp
    harness.cpp
    image_compare.cpp
    readback.cpp
    test_gpu.cpp
    ${SANDBOX_SCENE_SOURCES}
)
setup_game_target(render_image_test EXTRA_ASSETS
    "${CMAKE_SOURCE_DIR}/games/sandbox/assets"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets")
target_include_directories(render_image_test PRIVATE
    "${CMAKE_SOURCE_DIR}/tests/support"
    "${CMAKE_SOURCE_DIR}/games/sandbox/src")
target_link_libraries(render_image_test PRIVATE GTest::gtest)

if (EMSCRIPTEN)
    # Asyncify lets a readback wait for the browser as it does on desktop; the goldens ride in the preload bundle and
    # the results stay in the page's file system for tools/render_image_web.mjs to collect.
    target_compile_definitions(render_image_test PRIVATE
        RENDER_GOLDENS_DIR="/goldens"
        RENDER_IMAGE_OUTPUT_DIR="/render_image_output")
    target_link_options(render_image_test PRIVATE
        -sASYNCIFY
        -sASYNCIFY_STACK_SIZE=65536
        "SHELL:--preload-file ${CMAKE_CURRENT_SOURCE_DIR}/goldens@/goldens"
        "-sEXPORTED_RUNTIME_METHODS=['FS']")
    return()
endif ()

target_compile_definitions(render_image_test PRIVATE
    RENDER_GOLDENS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/goldens"
    RENDER_IMAGE_OUTPUT_DIR="${CMAKE_BINARY_DIR}/render_image_output")
# Each ctest run starts on an empty output folder, so summary.md lists this run's failures only (each test is its own
# process and appends to it). ctest runs this fixture first even when a filter leaves it out.
add_test(NAME render_image_output_clean
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${CMAKE_BINARY_DIR}/render_image_output")
set_tests_properties(render_image_output_clean PROPERTIES FIXTURES_SETUP render_image_output LABELS engine)
# A software adapter draws a Sandbox scene in seconds; the timeout leaves room for a slow runner.
# macOS draws on its GPU (no software adapter), which filters textures too differently for the goldens: run those by
# hand.
if (APPLE)
    set(IMAGE_TEST_FILTER TEST_FILTER "-Frames/Golden.*")
endif ()
gtest_discover_tests(render_image_test
    ${IMAGE_TEST_FILTER}
    PROPERTIES LABELS engine TIMEOUT 600 FIXTURES_REQUIRED render_image_output
    DISCOVERY_TIMEOUT 60)
add_dependencies(engine_tests render_image_test)
