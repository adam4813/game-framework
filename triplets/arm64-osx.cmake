# vcpkg's own arm64-osx triplet, with Dawn built Release only, as in x64-linux.cmake. CI's macOS leg uses it.
# vcpkg.json's overlay-triplets makes this file shadow the stock triplet of the same name for every preset.
include("${VCPKG_ROOT_DIR}/triplets/arm64-osx.cmake")

if (PORT STREQUAL "dawn")
    set(VCPKG_BUILD_TYPE release)
endif ()
