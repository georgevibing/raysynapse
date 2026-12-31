# SPDX-License-Identifier: MIT
# Windows x64, Visual Studio developer shell. See packaging/README.md.
cmake_minimum_required(VERSION 3.28)
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(glm "${root}/out/core/_deps/glm-src" CACHE PATH "GLM sources for first-frame")
if(NOT WIN32 OR NOT EXISTS "${producer}/CMakeCache.txt" OR NOT EXISTS "${glm}/CMakeLists.txt")
    message(FATAL_ERROR "Use Windows, -Dproducer=<native SDK build> and -Dglm=<GLM sources> before -P.")
endif()
file(REAL_PATH "${producer}" producer)
file(REAL_PATH "${glm}" glm)
load_cache("${producer}" READ_WITH_PREFIX sdk_ RAYSYNAPSE_INSTALL ENGINE_BUILD_DEVICE ENGINE_VULKAN
           BUILD_TESTING ENGINE_BUILD_SAMPLE glm_DIR SLANGC CMAKE_HOME_DIRECTORY Vulkan_INCLUDE_DIR Vulkan_LIBRARY)
if(NOT sdk_RAYSYNAPSE_INSTALL OR NOT sdk_ENGINE_BUILD_DEVICE OR
   sdk_BUILD_TESTING OR sdk_ENGINE_BUILD_SAMPLE OR NOT EXISTS "${sdk_SLANGC}" OR NOT sdk_glm_DIR)
    message(FATAL_ERROR "Build the native device SDK with tests and studio off. See packaging/README.md.")
endif()
if(EXISTS "${sdk_CMAKE_HOME_DIRECTORY}/engine/CMakeLists.txt")
    set(sdk_CMAKE_HOME_DIRECTORY "${sdk_CMAKE_HOME_DIRECTORY}/engine")
endif()

if(sdk_ENGINE_VULKAN)
    set(api vk)
    set(suffix spv)
    set(platform "-DVulkan_INCLUDE_DIR=${sdk_Vulkan_INCLUDE_DIR}" "-DVulkan_LIBRARY=${sdk_Vulkan_LIBRARY}")
else()
    set(api dx)
    set(suffix dxil)
endif()

# Keep only the build tools and Windows. Source compilation gets Slang by absolute path.
set(paths "$ENV{SystemRoot}/System32")
foreach(tool IN ITEMS cl rc ninja cmake)
    find_program(${tool}_path ${tool} REQUIRED)
    get_filename_component(dir "${${tool}_path}" DIRECTORY)
    list(APPEND paths "${dir}")
endforeach()
cmake_path(CONVERT "${paths}" TO_NATIVE_PATH_LIST paths)
set(ENV{PATH} "${paths}")
find_program(unexpected NAMES node nodejs python python3 py slangc PATHS ENV PATH NO_DEFAULT_PATH)
if(unexpected)
    message(FATAL_ERROR "Unexpected ${unexpected} in the native tool directories. Use a clean toolchain.")
endif()

file(MAKE_DIRECTORY "${root}/out")
file(REAL_PATH "${root}/out" output)
if(NOT output STREQUAL "${root}/out")
    message(FATAL_ERROR "Expected a local build directory at ${root}/out, got ${output}.")
endif()
string(RANDOM LENGTH 10 id)
set(work "${output}/native-${id}")
if(EXISTS "${work}" OR IS_SYMLINK "${work}")
    message(FATAL_ERROR "Refusing to overwrite ${work}. Run the check again.")
endif()
message(STATUS "Native consumer check in ${work}")
file(MAKE_DIRECTORY "${work}")
file(WRITE "${work}/path.txt" "$ENV{PATH}\n")
function(run)
    execute_process(COMMAND ${ARGV} WORKING_DIRECTORY "${work}" COMMAND_ERROR_IS_FATAL ANY)
endfunction()

# The installation path must no longer exist when either installed consumer configures.
run("${CMAKE_COMMAND}" --install "${producer}" --config Release --prefix "${work}/original")
set(prefix "${work}/moved SDK")
file(RENAME "${work}/original" "${prefix}" NO_REPLACE)
set(device "${prefix}/include/engine/device")
foreach(private IN ITEMS rhi graph passes tests
                         d3d12/effects.hpp webgpu/effects.hpp vulkan/effects.hpp
                         d3d12/draws.hpp webgpu/draws.hpp vulkan/draws.hpp d3d12/scene-view.hpp webgpu/scene-view.hpp vulkan/scene-view.hpp d3d12/page-view.hpp webgpu/page-view.hpp d3d12/scene-programs.hpp webgpu/scene-programs.hpp vulkan/scene-programs.hpp
                         d3d12/scene-traits.hpp webgpu/scene-traits.hpp vulkan/scene-traits.hpp
                         d3d12/cull.hpp vulkan/cull.hpp vulkan/field.hpp vulkan/output.hpp
                         vulkan/skins.hpp d3d12/field.hpp webgpu/field-copies.hpp webgpu/submission-check.hpp webgpu/depth-shaders.hpp
                         d3d12/scatter.hpp webgpu/scatter.hpp d3d12/lobes.hpp vulkan/lobes.hpp
                         d3d12/open-sky.hpp webgpu/open-sky.hpp d3d12/volumes.hpp webgpu/volumes.hpp vulkan/volumes.hpp
                         d3d12/weather.hpp webgpu/weather.hpp d3d12/air.hpp webgpu/air.hpp webgpu/parts.hpp d3d12/fog.hpp webgpu/fog.hpp
                         d3d12/contact-shadows.hpp webgpu/contact-shadows.hpp vulkan/depth-pass.hpp
                         d3d12/output.hpp webgpu/output.hpp d3d12/adaptive-resolve.hpp d3d12/bloom.hpp webgpu/bloom.hpp
                         d3d12/sky.hpp webgpu/sky.hpp d3d12/pictures.hpp
                         d3d12/reflections.hpp webgpu/reflections.hpp d3d12/targets.hpp d3d12/view-image.hpp webgpu/targets.hpp webgpu/next-window.hpp webgpu/pictures.hpp vulkan/pictures.hpp
                         vulkan/outline.hpp vulkan/page-marks.hpp vulkan/cloud-layer.hpp d3d12/ray-shadows.hpp vulkan/test-scene.hpp vulkan/test-sky.hpp
                         vulkan/hdr-tests.hpp
                         vulkan/light-surfaces.hpp vulkan/reflection.hpp d3d12/diffuse.hpp
                         d3d12/terrain-layers.hpp webgpu/terrain-layers.hpp vulkan/terrain.hpp)
    if(EXISTS "${device}/${private}")
        message(FATAL_ERROR "Private device input in the installed SDK: ${private}")
    endif()
endforeach()
foreach(backend IN ITEMS d3d12 webgpu)
    if(NOT EXISTS "${device}/${backend}/bend.hpp")
        message(FATAL_ERROR "The installed ${backend} SDK needs BendPass")
    endif()
endforeach()
if(NOT EXISTS "${device}/webgpu/cull.hpp")
    message(FATAL_ERROR "The installed cull probe needs webgpu/cull.hpp")
endif()
# Follow local device includes after relocation. Public headers must never
# depend on a pass implementation that the SDK deliberately leaves behind.
file(GLOB_RECURSE headers "${device}/*.hpp")
foreach(header IN LISTS headers)
    get_filename_component(folder "${header}" DIRECTORY)
    file(STRINGS "${header}" includes REGEX [[^[ 	]*#[ 	]*include[ 	]*"]])
    foreach(line IN LISTS includes)
        if(line MATCHES [[include[ 	]*"([^"]+)"]])
            set(input "${CMAKE_MATCH_1}")
            if(NOT EXISTS "${folder}/${input}" AND NOT EXISTS "${prefix}/include/${input}")
                message(FATAL_ERROR "${header} includes missing SDK file ${input}")
            endif()
        endif()
    endforeach()
endforeach()
file(COPY "${root}/engine" DESTINATION "${work}/source")
foreach(example IN ITEMS first-frame installed)
    file(COPY "${root}/examples/${example}/main.cpp" "${root}/examples/${example}/CMakeLists.txt"
         DESTINATION "${work}/${example}")
endforeach()
file(COPY "${root}/packaging/native/CMakeLists.txt" "${root}/examples/installed/main.cpp"
     DESTINATION "${work}/draw")

function(consume name project binary)
    set(build "${work}/${name}")
    run("${CMAKE_COMMAND}" -G Ninja -S "${work}/${project}" -B "${build}" -DCMAKE_BUILD_TYPE=Release
        -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF ${ARGN})
    if(name MATCHES "-sdk$")
        load_cache("${build}" READ_WITH_PREFIX used_ RaySynapse_DIR)
        if(NOT used_RaySynapse_DIR STREQUAL "${prefix}/lib/cmake/RaySynapse")
            message(FATAL_ERROR "${name} found ${used_RaySynapse_DIR} outside the moved SDK.")
        endif()
    endif()
    run("${CMAKE_COMMAND}" --build "${build}" --verbose)
    foreach(report IN ITEMS commands deps)
        execute_process(COMMAND ninja -C "${build}" -t ${report} OUTPUT_FILE "${build}/${report}.txt"
                        COMMAND_ERROR_IS_FATAL ANY)
    endforeach()
    execute_process(COMMAND dumpbin /dependents "${build}/${binary}.exe"
                    OUTPUT_FILE "${build}/imports.txt" COMMAND_ERROR_IS_FATAL ANY)
    foreach(report IN ITEMS commands deps imports)
        file(READ "${build}/${report}.txt" contents)
        string(REPLACE "\\" "/" contents "${contents}")
        string(TOLOWER "${contents}" contents)
        if(contents MATCHES "(^|[ /\"])(node(js)?|python[0-9.]*|py)([.]exe|[.]dll|[ \r\n\"])")
            message(FATAL_ERROR "${name} depends on a scripting tool. Inspect ${build}/${report}.txt.")
        endif()
        if(name MATCHES "-sdk$")
            foreach(input IN ITEMS "${work}/original/" "${work}/source/" "${root}/engine/"
                                   "${producer}/" "${sdk_CMAKE_HOME_DIRECTORY}/" "slangc.exe")
                string(TOLOWER "${input}" needle)
                string(FIND "${contents}" "${needle}" found)
                if(NOT found EQUAL -1)
                    message(FATAL_ERROR "${name} still uses ${input}. Inspect ${build}/${report}.txt.")
                endif()
            endforeach()
        endif()
    endforeach()
    if(binary STREQUAL "first-frame" OR hardware)
        run("${CMAKE_CTEST_COMMAND}" --test-dir "${build}" -V --no-tests=error)
    endif()
endfunction()
set(library -DBUILD_TESTING=OFF -DENGINE_BUILD_SAMPLE=OFF "-DRAYSYNAPSE_ROOT=${work}/source")
consume(cpu-source first-frame first-frame ${library} "-DFETCHCONTENT_SOURCE_DIR_GLM=${glm}")
consume(${api}-source draw player/first-draw ${library} ${platform}
        "-DENGINE_VULKAN=${sdk_ENGINE_VULKAN}" "-Dglm_DIR=${sdk_glm_DIR}" "-DSLANGC=${sdk_SLANGC}")
set(package ${platform} "-DCMAKE_PREFIX_PATH=${prefix}" "-Dglm_DIR=${sdk_glm_DIR}")
consume(cpu-sdk first-frame first-frame ${package} -DRAYSYNAPSE_USE_PACKAGE=ON)
consume(${api}-sdk installed player/first-draw ${package})
foreach(program IN ITEMS forward-vs forward-ps hud-vs hud-ps)
    run("${CMAKE_COMMAND}" -E compare_files "${work}/${api}-source/player/shaders/${program}.${suffix}"
        "${work}/${api}-sdk/player/shaders/${program}.${suffix}")
endforeach()
if(hardware)
    run("${CMAKE_COMMAND}" -E compare_files "${work}/${api}-source/frame.png" "${work}/${api}-sdk/frame.png")
    message(STATUS "Source and SDK triangle images match. Inspect the adapter and images in ${work}.")
else()
    message(STATUS "Native builds and CPU tests passed. Run with -Dhardware=ON to compare triangle images.")
endif()
