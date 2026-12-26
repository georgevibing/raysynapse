vcpkg_check_linkage(ONLY_STATIC_LIBRARY)
vcpkg_download_distfile(archive
    URLS "https://github.com/georgevibing/raysynapse/releases/download/v${VERSION}/raysynapse-${VERSION}-sdk.tar.gz"
    FILENAME "raysynapse-${VERSION}-sdk.tar.gz"
    SHA512 96a9a989cdd6080b021a1070b5c425dc6a3e16cdfbb84afce5de0a7d0b61649c39e74d197f8f2b4f863cb89a8967a4513d1929d06375c0e6745fc54a4e6fa85f
)
vcpkg_extract_source_archive(src ARCHIVE "${archive}")
vcpkg_check_features(OUT_FEATURE_OPTIONS options FEATURES
    animation ENGINE_BUILD_ANIMATION
    assets ENGINE_BUILD_ASSETS
    device ENGINE_BUILD_DEVICE
    editor ENGINE_BUILD_EDITOR
    input ENGINE_BUILD_INPUT
    material-json ENGINE_MATERIAL_JSON
    materials ENGINE_BUILD_MATERIALS
    navigation ENGINE_BUILD_NAVIGATION
    physics ENGINE_BUILD_PHYSICS
    save ENGINE_BUILD_SAVE
    shaping ENGINE_BUILD_SHAPING
    sound ENGINE_BUILD_SOUND
    text ENGINE_BUILD_TEXT
)
if(ENGINE_BUILD_DEVICE)
    find_program(compiler NAMES slangc PATHS "${CURRENT_HOST_INSTALLED_DIR}/tools/shader-slang"
                 REQUIRED NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
    list(APPEND options "-DSLANGC=${compiler}")
endif()
# Sources that a module compiles in, at the releases of engine/physics/jolt.cmake and engine/text/harfbuzz.cmake.
function(bundle name url filename sha512)
    vcpkg_download_distfile(file URLS "${url}" FILENAME "${filename}" SHA512 "${sha512}")
    vcpkg_extract_source_archive(folder ARCHIVE "${file}" SOURCE_BASE "${name}")
    string(TOUPPER "${name}" id)
    list(APPEND options "-DFETCHCONTENT_SOURCE_DIR_${id}=${folder}")
    set(options "${options}" PARENT_SCOPE)
endfunction()
if(ENGINE_BUILD_PHYSICS)
    bundle(jolt "https://codeload.github.com/jrouwe/JoltPhysics/tar.gz/refs/tags/v5.7.0" "jolt-physics-5.7.0.tar.gz"
        bacc3bba8b91f63c5e18c2fb1eb9e56b3d301214cf465c30ceca8995aeb016a24e8fcfc9d3f52f6458e03727707b14438b40127acb348b22b3ebd780623ec5f2)
endif()
if(ENGINE_BUILD_SHAPING)
    bundle(harfbuzz "https://github.com/harfbuzz/harfbuzz/releases/download/15.2.0/harfbuzz-15.2.0.tar.xz" "harfbuzz-15.2.0.tar.xz"
        8fc95eef4bd90768532f481f0ec9a0a90a7f1fefecb28965ec4f9f1018df0c175403cc7e9fa2ae0626123c8b0193414b4d31f7ce5628cb073b3ee00c780074ff)
    bundle(sheenbidi "https://codeload.github.com/Tehreer/SheenBidi/tar.gz/refs/tags/v3.1.0" "sheenbidi-3.1.0.tar.gz"
        e8561ac068fa94d0843bb583e9e3cf89b495ca81f790e4fa852f180b1ed4c52baa3d3cd968b276924c438890dedb83b68eeed32ccc15b2aef05f4d8f8234af91)
endif()
vcpkg_cmake_configure(
    SOURCE_PATH "${src}"
    OPTIONS
        -DBUILD_TESTING=OFF
        -DRAYSYNAPSE_INSTALL=ON
        -DRAYSYNAPSE_PACKAGE_VERSION=${VERSION}
        -DFETCHCONTENT_FULLY_DISCONNECTED=ON
        ${options}
)
vcpkg_cmake_install()
vcpkg_cmake_config_fixup(CONFIG_PATH lib/cmake/RaySynapse)
file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include" "${CURRENT_PACKAGES_DIR}/debug/share")
# Header filters leave directories for shader sources, JS and tests. The GLM-only
# package also has no archives after the CMake config files move to share/.
foreach(dir IN ITEMS include/engine/device/shaders include/engine/device/tests/installed
                     include/engine/device/tests include/engine/editor/web lib debug/lib debug)
    file(GLOB children "${CURRENT_PACKAGES_DIR}/${dir}/*")
    if(NOT children)
        file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/${dir}")
    endif()
endforeach()
# Ours, and those of the libraries that the chosen modules compile in.
file(GLOB licenses "${CURRENT_PACKAGES_DIR}/share/raysynapse/licenses/*.txt")
list(PREPEND licenses "${src}/LICENSE")
vcpkg_install_copyright(FILE_LIST ${licenses})
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
