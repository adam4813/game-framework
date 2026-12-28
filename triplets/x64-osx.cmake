# vcpkg's own x64-osx triplet, with Dawn built Release only, as in x64-linux.cmake, and buildable with the macOS 13 SDK
# (dawn_macos_sdk13.h says how). vcpkg.json's overlay-triplets makes this file shadow the stock triplet of the same name
# for every preset.
include("${VCPKG_ROOT_DIR}/triplets/community/x64-osx.cmake")

if (PORT STREQUAL "dawn")
    set(VCPKG_BUILD_TYPE release)
    set(VCPKG_C_FLAGS "")
    set(VCPKG_CXX_FLAGS "-include \"${CMAKE_CURRENT_LIST_DIR}/dawn_macos_sdk13.h\"")
    # Rebuild Dawn when the header changes.
    list(APPEND VCPKG_HASH_ADDITIONAL_FILES "${CMAKE_CURRENT_LIST_DIR}/dawn_macos_sdk13.h")
endif ()
