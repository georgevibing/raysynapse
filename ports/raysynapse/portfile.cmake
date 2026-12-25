vcpkg_check_linkage(ONLY_STATIC_LIBRARY)
vcpkg_download_distfile(archive
    URLS "https://github.com/georgevibing/raysynapse/releases/download/v${VERSION}/raysynapse-${VERSION}-sdk.tar.gz"
    FILENAME "raysynapse-${VERSION}-sdk.tar.gz"
    SHA512 23453c95c82f758273785b2dfa65fa8ef00a14a3e199f40ef015b2356e3bcd6c020092c994f42d0818c28ac637e2c2fafcf5fcef2aa0d18439646ed4913487c5
)
vcpkg_extract_source_archive(src ARCHIVE "${archive}")
vcpkg_check_features(OUT_FEATURE_OPTIONS options FEATURES
    animation ENGINE_BUILD_ANIMATION
    assets ENGINE_BUILD_ASSETS
    device ENGINE_BUILD_DEVICE
    editor ENGINE_BUILD_EDITOR
    material-json ENGINE_MATERIAL_JSON
    materials ENGINE_BUILD_MATERIALS
    sound ENGINE_BUILD_SOUND
    text ENGINE_BUILD_TEXT
)
if(ENGINE_BUILD_DEVICE)
    find_program(compiler NAMES slangc PATHS "${CURRENT_HOST_INSTALLED_DIR}/tools/shader-slang"
                 REQUIRED NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
    list(APPEND options "-DSLANGC=${compiler}")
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
set(licenses "${src}/LICENSE")
if(ENGINE_BUILD_SOUND)
    list(APPEND licenses "${src}/engine/sound/third-party/LICENSE.txt")
endif()
vcpkg_install_copyright(FILE_LIST ${licenses})
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
