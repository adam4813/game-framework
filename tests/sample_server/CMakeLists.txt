# The smallest Server program: proves setup_server_target and engine::RunHeadless, stopping it with real signals.
add_executable(sample_server main.cpp)
setup_server_target(sample_server ROOT_ASSETS config)

if (NOT EMSCRIPTEN)
    add_engine_test(sample_server_test sample_server_test.cpp)
    target_compile_definitions(sample_server_test PRIVATE SAMPLE_SERVER_PATH="$<TARGET_FILE:sample_server>")
    if (WIN32)
        target_link_libraries(sample_server_test PRIVATE ws2_32)
    endif ()
    add_dependencies(sample_server_test sample_server)
    add_dependencies(engine_tests sample_server)
endif ()
