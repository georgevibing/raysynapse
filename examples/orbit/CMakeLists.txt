cmake_minimum_required(VERSION 3.28)
project(TidalRelay LANGUAGES CXX)

# Tidal Relay. Windows builds orbit.exe on D3D12, Emscripten builds the WebGPU
# page and any other host builds only the CPU tests. The models and maps are in
# lagoon.glb beside this file, so no build needs Blender. Node compiles them.
set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RaySynapse checkout")
if(EMSCRIPTEN OR WIN32)
    set(RAYSYNAPSE_BUILD_DEVICE ON)
endif()
# The tide gardens and Quality::materialMaps need this in the device library.
set(RAYSYNAPSE_MATERIAL_MAPS ON)
set(RAYSYNAPSE_BUILD_ASSETS ON)
set(RAYSYNAPSE_BUILD_TEXT ON)
set(RAYSYNAPSE_BUILD_MATERIALS ON)
set(BUILD_TESTING OFF)
add_subdirectory("${RAYSYNAPSE_ROOT}/raysynapse" renderer)

find_program(ORBIT_NODE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
if(NOT EXISTS "${RAYSYNAPSE_ROOT}/node_modules/@gltf-transform/core")
    message(FATAL_ERROR "The model compiler is not installed. Run once in ${RAYSYNAPSE_ROOT}: pnpm install --frozen-lockfile")
endif()
set(models "${CMAKE_CURRENT_SOURCE_DIR}/lagoon.glb")
set(assets "${CMAKE_CURRENT_BINARY_DIR}/assets")
set(font "${CMAKE_CURRENT_SOURCE_DIR}/fonts/Fredoka-SemiBold.ttf")
file(GLOB compiler CONFIGURE_DEPENDS "${RAYSYNAPSE_ROOT}/raysynapse/assets/*.mjs" "${RAYSYNAPSE_ROOT}/raysynapse/animation/model*.mjs")
add_custom_command(OUTPUT "${assets}/lagoon.pack" "${assets}/Fredoka-SemiBold.ttf"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${assets}"
    COMMAND "${ORBIT_NODE}" "${RAYSYNAPSE_ROOT}/raysynapse/animation/model.mjs" "${models}" "${assets}/lagoon.pack" --no-virtual-geometry
    COMMAND "${CMAKE_COMMAND}" -E copy "${font}" "${assets}/Fredoka-SemiBold.ttf"
    DEPENDS "${models}" "${font}" ${compiler}
    COMMENT "Compiling the lagoon models"
    VERBATIM)
add_custom_target(orbit-assets DEPENDS "${assets}/lagoon.pack" "${assets}/Fredoka-SemiBold.ttf")

if(EMSCRIPTEN OR WIN32)
    set(player "${CMAKE_CURRENT_BINARY_DIR}/player")
    add_executable(orbit main.cpp)
    add_dependencies(orbit orbit-assets)
    target_link_libraries(orbit PRIVATE RaySynapse::render RaySynapse::assets RaySynapse::materials RaySynapse::text RaySynapse::device)
    target_compile_features(orbit PRIVATE cxx_std_23)
    set_target_properties(orbit PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${player}"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${player}"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${player}"
        RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${player}"
        RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${player}")
    # New models relink the player, which also copies them beside it.
    set_property(TARGET orbit APPEND PROPERTY LINK_DEPENDS "${assets}/lagoon.pack" "${assets}/Fredoka-SemiBold.ttf")
    raysynapse_stage_pipeline(orbit)
    raysynapse_stage_photometric(orbit)
    raysynapse_stage_hud(orbit)
    raysynapse_stage_material(orbit NAME lagoon SOURCE shaders/lagoon.slang VERTEX)
    raysynapse_stage_material(orbit NAME rope SOURCE shaders/rope.slang VERTEX)
    raysynapse_stage_material(orbit NAME water SOURCE shaders/water.slang)
    raysynapse_stage_material(orbit NAME surge SOURCE shaders/surge.slang VERTEX)
    raysynapse_stage_material(orbit NAME puff SOURCE shaders/puff.slang)
    raysynapse_stage_material(orbit NAME wake SOURCE shaders/wake.slang)
    raysynapse_stage_material(orbit NAME collar SOURCE shaders/collar.slang)
endif()

if(EMSCRIPTEN)
    # Automatic resolution, with the frame check of the starter. Both become exports of orbit.js.
    set(support "${RAYSYNAPSE_ROOT}/examples/starter/template/host/web/support.js")
    set_target_properties(orbit PROPERTIES SUFFIX ".js" CXX_SCAN_FOR_MODULES OFF)
    target_link_options(orbit PRIVATE -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createOrbit
        -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576 -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1
        -sEXPORTED_RUNTIME_METHODS=UTF8ToString --no-entry
        "SHELL:--preload-file \"${assets}@/assets\""
        "SHELL:--extern-post-js \"${CMAKE_CURRENT_SOURCE_DIR}/pace.mjs\""
        "SHELL:--extern-post-js \"${support}\"")
    set_property(TARGET orbit APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/compress.mjs"
        "${CMAKE_CURRENT_SOURCE_DIR}/pace.mjs" "${support}")
    # 50 MB of decoded maps and vertices become 5 MB. The page puts them together again.
    add_custom_command(TARGET orbit POST_BUILD
        COMMAND "${ORBIT_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/compress.mjs" "${player}/orbit.data" "${assets}/lagoon.pack" "${models}"
        VERBATIM)
    add_custom_target(orbit-ui ALL COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/web" "${player}" VERBATIM)
    add_dependencies(orbit orbit-ui)
elseif(WIN32)
    target_compile_definitions(orbit PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    target_link_libraries(orbit PRIVATE user32 psapi)
    if(MSVC)
        target_compile_options(orbit PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc)
    endif()
    add_custom_command(TARGET orbit POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different "${assets}" "${player}/assets"
        VERBATIM)
endif()

# Rules, scene, water and pools. Links no device library and needs no GPU.
if(NOT EMSCRIPTEN)
    enable_testing()
    add_executable(orbit-tests tests.cpp)
    add_dependencies(orbit-tests orbit-assets)
    target_compile_definitions(orbit-tests PRIVATE "ORBIT_ASSETS=\"${assets}\"")
    target_link_libraries(orbit-tests PRIVATE RaySynapse::render RaySynapse::assets)
    target_compile_features(orbit-tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_definitions(orbit-tests PRIVATE NOMINMAX)
        target_compile_options(orbit-tests PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc)
    endif()
    add_test(NAME orbit-tests COMMAND orbit-tests)
    # Automatic resolution of the browser player, with made-up frame times.
    add_test(NAME orbit-pace COMMAND "${ORBIT_NODE}" --test "${CMAKE_CURRENT_SOURCE_DIR}/pace.test.mjs")
endif()
