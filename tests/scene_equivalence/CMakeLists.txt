add_executable(scene_equivalence_test
    main.cpp
)

target_include_directories(scene_equivalence_test PRIVATE
    "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/tests/support"
    "${STB_INCLUDE_DIRS}"
)

target_compile_definitions(scene_equivalence_test PUBLIC
    GLM_ENABLE_EXPERIMENTAL GLM_GTC_INLINE_NAMESPACE GLM_EXT_INLINE_NAMESPACE GLM_GTX_INLINE_NAMESPACE
    SPDLOG_ACTIVE_LEVEL=SPDLOG_LEVEL_WARN
)

# GTest for the EngineWorld fixture (tests/support), which reports failures through it; this test has its own main.
target_link_libraries(scene_equivalence_test PRIVATE engine_lib GTest::gtest)

# JSON, AngelScript and C++ authoring must build the same world (known open mismatches excepted).
# From the repo root, as the committed output is made (README, "Scene Equivalence Test"), so the fixture's files under
# tests/scene_equivalence/ (a surface shader's shaders.json) are read the same way.
add_test(NAME scene_equivalence
    COMMAND scene_equivalence_test "${CMAKE_CURRENT_BINARY_DIR}/scene_test_output"
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
set_tests_properties(scene_equivalence PROPERTIES LABELS engine)
if (TARGET engine_tests)
    add_dependencies(engine_tests scene_equivalence_test)
endif ()
