# Runtime files a WebGPU (Dawn) executable needs beside it on Windows. Call it on a Game Target and on a test that
# creates a device; it does nothing in the raylib build, on the web and on Linux (Dawn links statically there).
#
#   engine_copy_webgpu_runtime(<target>)
#
# - dxcompiler.dll and dxil.dll: Dawn's D3D12 backend loads them at device creation, so nothing links them and vcpkg's
#   applocal copy never sees them. They're copied by path because the directx-dxc port's Microsoft::DXIL target
#   misspells its Release location (IMPORTED_LOCATION_RELASE). dxil.dll ships with the game (2 MB).
# - webgpu_dawn.dll and abseil_dll.dll into Debug folders: Dawn is built Release only (triplets/x64-windows.cmake), so
#   applocal, which reads the Debug tree for a Debug exe, finds neither. A Release exe gets them from applocal.
include_guard(GLOBAL)

function(engine_copy_webgpu_runtime target)
    if (NOT ENGINE_RENDERER STREQUAL "webgpu" OR NOT WIN32)
        return()
    endif ()
    set(bin "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin")
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${bin}/dxcompiler.dll" "${bin}/dxil.dll"
            "$<$<CONFIG:Debug>:${bin}/webgpu_dawn.dll;${bin}/abseil_dll.dll>"
            "$<TARGET_FILE_DIR:${target}>"
        COMMAND_EXPAND_LISTS
        VERBATIM
    )
endfunction()
