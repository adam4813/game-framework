# Sandbox unit tests. Each links sandbox_lib and runs a headless engine world, with the game's own assets as its asset
# directory. CI's Build Games workflow builds `sandbox_tests` and runs `ctest -L sandbox`, so every test registered here
# joins both.
add_custom_target(sandbox_tests)

function(add_sandbox_test test_name)
    add_executable(${test_name} ${ARGN})
    target_link_libraries(${test_name} PRIVATE GTest::gtest engine_test_main sandbox_lib)
    target_compile_definitions(${test_name} PRIVATE
        SANDBOX_TEST_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../assets")
    gtest_discover_tests(${test_name} PROPERTIES LABELS sandbox)
    add_dependencies(sandbox_tests ${test_name})
endfunction()

# The title scene's scene list: rows, selection, scrolling and activation
add_sandbox_test(sandbox_scene_list_test
    scene_list_test.cpp
)

# The Tilemap scene's player: the "move" Action's keys to tiles
add_sandbox_test(sandbox_grid_movement_test
    grid_movement_test.cpp
)
