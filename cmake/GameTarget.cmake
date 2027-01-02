# The commands that copy a target's assets, each with a <dest> placeholder: the root assets/ (or only its ROOT_ASSETS
# folders), then the calling folder's own assets/ over them, then EXTRA_ASSETS.
function(engine_asset_copy_commands out root_assets extra_assets)
    set(commands)
    if (root_assets)
        foreach (dir IN LISTS root_assets)
            list(APPEND commands
                COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${CMAKE_SOURCE_DIR}/assets/${dir} <dest>/${dir})
        endforeach ()
    else ()
        list(APPEND commands COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${CMAKE_SOURCE_DIR}/assets <dest>)
    endif ()
    if (EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/assets AND NOT CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
        list(APPEND commands
            COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${CMAKE_CURRENT_SOURCE_DIR}/assets <dest>)
    endif ()
    foreach (dir IN LISTS extra_assets)
        list(APPEND commands COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${dir} <dest>)
    endforeach ()
    set(${out} "${commands}" PARENT_SCOPE)
endfunction()

# Desktop: `<target>_assets` copies the assets beside the executable. An always-run target rather than a POST_BUILD step:
# POST_BUILD runs only when the executable relinks, so an edited level, shader or model stayed stale until some C++
# changed. copy_directory_if_different keeps an unchanged tree cheap.
function(engine_add_asset_copy_target target commands)
    list(TRANSFORM commands REPLACE "<dest>" "$<TARGET_FILE_DIR:${target}>/assets")
    add_custom_target(${target}_assets ALL
        ${commands}
        COMMENT "Copying assets to ${target} build directory"
    )
    add_dependencies(${target} ${target}_assets)
endfunction()

# What every program built from a game's sources gets, whichever engine library it links.
function(engine_setup_program target)
    target_compile_options(${target} PRIVATE ${GAME_COMPILE_OPTS})
    setup_tracy(${target})
    # The calling game's project() version; empty for targets defined in the root project.
    if (PROJECT_VERSION)
        target_compile_definitions(${target} PRIVATE GAME_VERSION="${PROJECT_VERSION}")
    endif ()
endfunction()

# A Game Target's headless program, `<game>_server`: a main.cpp that calls engine::RunHeadless, plus the game's sources.
# It links engine_lib alone, so presentation code among those sources fails to link. Call right after add_executable,
# and after setup_game_target when the same folder has both: the two then share one build folder, one asset copy and the
# saves/ beside them.
#
#   setup_server_target(<target> [ROOT_ASSETS <dir>...] [EXTRA_ASSETS <dir>...])
#
# The asset arguments are setup_game_target's, and count only without a game in the folder to share a copy with. Web
# builds leave the target out.
function(setup_server_target target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "" "ROOT_ASSETS;EXTRA_ASSETS")
    if (EMSCRIPTEN)
        set_target_properties(${target} PROPERTIES EXCLUDE_FROM_ALL TRUE)
        return()
    endif ()
    if (NOT PROJECT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR AND NOT target STREQUAL "${PROJECT_NAME}_server")
        message(FATAL_ERROR "setup_server_target(${target}): the Server of '${PROJECT_NAME}' must be named "
            "'${PROJECT_NAME}_server'")
    endif ()

    engine_setup_program(${target})
    target_link_libraries(${target} PRIVATE game_framework::engine_lib)

    get_property(game DIRECTORY PROPERTY ENGINE_GAME_TARGET)
    if (game)
        # The folder is the game's too, so linking the Server must leave it the DLLs the game loads.
        engine_copy_webgpu_runtime(${target})
        add_dependencies(${target} ${game}_assets)
        return()
    endif ()
    engine_asset_copy_commands(commands "${ARG_ROOT_ASSETS}" "${ARG_EXTRA_ASSETS}")
    engine_add_asset_copy_target(${target} "${commands}")
endfunction()

# Shared setup for every Game Target executable (ADR-0006): engine link (engine_presentation, so engine_lib too), compile options, Tracy,
# the asset copy next to the binary, and the Emscripten link flags. Call right after add_executable.
# Reads GAME_COMPILE_OPTS from the root CMakeLists.txt.
#
#   setup_game_target(<target> [ROOT_ASSETS <dir>...] [EXTRA_ASSETS <dir>...] [SHELL_FILE <file>])
#
# A game's executable target takes its project() name, which can differ from the games/<folder> name
# (games/signal-room declares project(signal_room)). CI's Build Games workflow reads the project() name to
# find the target, its `<target>_tests` aggregate and its `<target>` CTest label.
#
# Assets: the shared root assets/ is copied first, then the calling game's own assets/ folder (if it
# has one) is layered over it, so both resolve under the same runtime asset directory. ROOT_ASSETS
# limits the root copy to the listed top-level folders (e.g. `shaders config` for a game that
# brings all its own content and needs only the engine's). EXTRA_ASSETS layers more asset folders (absolute paths)
# over those, in order: a test that runs a game's scenes (tests/render_images) takes that game's assets/ this way.
#
# WASM shell: the default page is the Framework's tools/wasm_shell.html (canvas-only, right-click menu
# suppressed), resolved against this file so it works when the Framework is fetched into a game. SHELL_FILE
# <file> replaces it with the game's own page (a relative path is taken from the game's source folder); keep
# the `{{{ SCRIPT }}}` placeholder and a `#canvas` element in it.
function(setup_game_target target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "SHELL_FILE" "ROOT_ASSETS;EXTRA_ASSETS")
    # Framework tools/, found from this file rather than CMAKE_SOURCE_DIR (the game's root when fetched).
    cmake_path(ABSOLUTE_PATH CMAKE_CURRENT_FUNCTION_LIST_DIR NORMALIZE OUTPUT_VARIABLE FRAMEWORK_CMAKE_DIR)
    set(FRAMEWORK_TOOLS_DIR ${FRAMEWORK_CMAKE_DIR}/../tools)

    # Targets defined in the root project (tests/wasm_link) aren't Game Targets and skip the check.
    if (NOT PROJECT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR AND NOT target STREQUAL PROJECT_NAME)
        message(FATAL_ERROR
            "setup_game_target(${target}): a Game Target's executable must take its project() name "
            "'${PROJECT_NAME}', which CI builds it by")
    endif ()

    engine_setup_program(${target})
    target_link_libraries(${target} PRIVATE game_framework::engine_presentation)
    engine_copy_webgpu_runtime(${target})

    engine_asset_copy_commands(ASSET_COPY_COMMANDS "${ARG_ROOT_ASSETS}" "${ARG_EXTRA_ASSETS}")

    if (NOT EMSCRIPTEN)
        engine_add_asset_copy_target(${target} "${ASSET_COPY_COMMANDS}")
        # For setup_server_target in the same folder. Not PROJECT_NAME: a fetching project may name its game otherwise.
        set_property(DIRECTORY PROPERTY ENGINE_GAME_TARGET ${target})
        return()
    endif ()

    # Staged before link so --preload-file packs the merged tree; cleared first so a deleted source
    # asset doesn't linger in the bundle.
    set(STAGED_ASSETS ${CMAKE_CURRENT_BINARY_DIR}/assets)
    list(TRANSFORM ASSET_COPY_COMMANDS REPLACE "<dest>" "${STAGED_ASSETS}")
    add_custom_command(TARGET ${target} PRE_LINK
        COMMAND ${CMAKE_COMMAND} -E rm -rf ${STAGED_ASSETS}
        ${ASSET_COPY_COMMANDS}
        COMMENT "Copying assets for ${target} WASM build"
        VERBATIM
    )

    # The heap starts at 64 MB and grows as needed. Past the maximum (512 MB) an allocation fails and the game dies with
    # "memory access out of bounds", so leave room for peaks: Sandbox's 20,000-cube stress reaches 160 MB.
    set(INITIAL_MEMORY_BYTES 67108864)
    set(MAXIMUM_MEMORY_BYTES 536870912)

    if (ARG_SHELL_FILE)
        cmake_path(ABSOLUTE_PATH ARG_SHELL_FILE BASE_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} NORMALIZE OUTPUT_VARIABLE SHELL_FILE)
        if (NOT EXISTS ${SHELL_FILE})
            message(FATAL_ERROR "setup_game_target(${target}): SHELL_FILE '${SHELL_FILE}' doesn't exist")
        endif ()
    else ()
        set(SHELL_FILE ${FRAMEWORK_TOOLS_DIR}/wasm_shell.html)
    endif ()
    set_target_properties(${target} PROPERTIES SUFFIX ".html"
        LINK_DEPENDS "${SHELL_FILE};${FRAMEWORK_TOOLS_DIR}/wasm_abort.js;${FRAMEWORK_TOOLS_DIR}/wasm_audio_unlock.js;${FRAMEWORK_TOOLS_DIR}/wasm_webgpu.js")
    target_link_options(${target} PRIVATE
        -sWASM=1
        -sFORCE_FILESYSTEM=1
        -sINITIAL_MEMORY=${INITIAL_MEMORY_BYTES}
        -sMAXIMUM_MEMORY=${MAXIMUM_MEMORY_BYTES}
        -sALLOW_MEMORY_GROWTH=1
        --preload-file ${STAGED_ASSETS}@/assets
        # Canvas-only page so the window-sized canvas fits an itch.io iframe without clipping.
        "SHELL:--shell-file ${SHELL_FILE}"
        -sSTACK_SIZE=512KB
        # SHELL: keeps each flag paired with its path; CMake would de-duplicate a bare repeated --pre-js.
        "SHELL:--pre-js ${FRAMEWORK_TOOLS_DIR}/wasm_abort.js"
        # Asks for the GPU device before main, and sizes the canvas for the SDL3 window.
        "SHELL:--pre-js ${FRAMEWORK_TOOLS_DIR}/wasm_webgpu.js"
        "SHELL:--pre-js ${FRAMEWORK_TOOLS_DIR}/wasm_audio_unlock.js"
        "$<$<CONFIG:Debug>:-sASSERTIONS -sSTACK_OVERFLOW_CHECK=2>"
        "$<$<NOT:$<CONFIG:Debug>>:-O3;--closure 1>")

    message(STATUS "Emscripten configuration applied to ${target}")
    message(STATUS "Memory: Initial ${INITIAL_MEMORY_BYTES} bytes, Maximum ${MAXIMUM_MEMORY_BYTES} bytes")
endfunction()

# engine_copy_webgpu_runtime, which setup_game_target calls.
include(${CMAKE_CURRENT_LIST_DIR}/WebGpuRuntime.cmake)
