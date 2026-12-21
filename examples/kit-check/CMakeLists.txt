cmake_minimum_required(VERSION 3.28)
project(KitCheck LANGUAGES CXX)
set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RaySynapse checkout")
set(ENGINE_BUILD_DEVICE ON)
set(ENGINE_BUILD_TEXT ON)
set(ENGINE_BUILD_ASSETS ON)    # With animation: the stage, for the terrain check on a Stage.
set(ENGINE_BUILD_ANIMATION ON)
set(BUILD_TESTING OFF)
add_subdirectory("${RAYSYNAPSE_ROOT}/engine" renderer)
option(KIT_CHECK_COST "Add kit-check --cost, which times materialVertex with D3D12 timestamps" OFF)
option(KIT_CHECK_OUTPUT_HISTORY "Force output-sized history in kit-check --temporal" OFF)
option(KIT_CHECK_TEMPORAL_EFFECTS "Exercise 67% temporal views in --exposure and --options" OFF)
option(KIT_CHECK_TEMPORAL_CEILING "Capture the spatial reference for kit-check --temporal on Windows" OFF)
set(KIT_CHECK_CEILING_GRID "8" CACHE STRING "Spatial samples along each axis for KIT_CHECK_TEMPORAL_CEILING (8 or 16)")
option(KIT_CHECK_FSR2 "Measure AMD FSR 2.2.1 using kit-check --temporal on Windows D3D12" OFF)
option(KIT_CHECK_SSSR "Measure AMD FidelityFX SSSR 1.5 using kit-check --reflections on Windows D3D12" OFF)
if(KIT_CHECK_COST AND NOT EMSCRIPTEN)
    target_compile_definitions(engine-device PUBLIC ENGINE_STUDIO_BENCHMARK=1)
endif()

set(folder "${CMAKE_CURRENT_BINARY_DIR}/player")
set(starter "${CMAKE_CURRENT_SOURCE_DIR}/../starter/template")
add_executable(kit-check main.cpp)
if(KIT_CHECK_TEMPORAL_CEILING)
    if(NOT WIN32 OR KIT_CHECK_FSR2 OR KIT_CHECK_OUTPUT_HISTORY OR KIT_CHECK_SSSR)
        message(FATAL_ERROR "Use a separate Windows build for KIT_CHECK_TEMPORAL_CEILING without FSR, SSSR or forced history")
    endif()
    if(NOT KIT_CHECK_CEILING_GRID MATCHES "^(8|16)$")
        message(FATAL_ERROR "Choose KIT_CHECK_CEILING_GRID=8 (64 samples) or 16 (256 samples)")
    endif()
    target_compile_definitions(kit-check PRIVATE KIT_CHECK_TEMPORAL_CEILING=${KIT_CHECK_CEILING_GRID})
endif()
if(KIT_CHECK_SSSR)
    include(sssr.cmake)
    kit_check_sssr()
    target_compile_definitions(kit-check PRIVATE KIT_CHECK_SSSR=1)
endif()
if(KIT_CHECK_TEMPORAL_EFFECTS)
    target_compile_definitions(kit-check PRIVATE KIT_CHECK_TEMPORAL_EFFECTS=1)
endif()
if(KIT_CHECK_OUTPUT_HISTORY OR KIT_CHECK_FSR2)
    target_compile_definitions(kit-check PRIVATE KIT_CHECK_OUTPUT_HISTORY=1)
endif()
if(KIT_CHECK_FSR2)
    include(fsr.cmake)
    kit_check_fsr()
    target_compile_definitions(kit-check PRIVATE KIT_CHECK_FSR2=1)
endif()
set_target_properties(kit-check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${folder}")
target_link_libraries(kit-check PRIVATE engine::device engine::text engine::stage)
engine_stage_forward(kit-check)
engine_stage_pipeline(kit-check)
engine_stage_photometric(kit-check DIRECTIONAL_REFINEMENT)
engine_stage_photometric_cutouts(kit-check)
engine_stage_differential_motion(kit-check)
engine_stage_joint_filtering(kit-check)
engine_stage_indirect_light(kit-check)
engine_stage_output(kit-check)
engine_stage_fog(kit-check) # The fog check.
engine_stage_bloom(kit-check) # kit-check --bloom: the bloom pyramid.
engine_stage_reflections(kit-check) # kit-check --reflections: screen-space reflections.
engine_stage_ambient_occlusion(kit-check) # The occlusion check.
engine_stage_bend(kit-check) # The occlusion check bends a stalk with Quality::computeBend.
engine_stage_atmosphere(kit-check) # The exposure check's atmosphere steps.
engine_stage_lobes(kit-check) # The material lobe check (--lobes).
engine_stage_page_filters(kit-check) # kit-check --receiver: compact and hard page filters.
engine_stage_material(kit-check NAME toon SOURCE "${starter}/shaders/toon.slang" OCCLUSION)
engine_stage_material(kit-check NAME dissolve SOURCE "${starter}/shaders/dissolve.slang")
engine_stage_material(kit-check NAME wave SOURCE wave.slang VERTEX OCCLUSION)
engine_stage_terrain_layers(kit-check) # The terrain check's textured layers.
engine_stage_skinning(kit-check) # The vertex check poses a bar on the GPU.
if(KIT_CHECK_COST AND NOT EMSCRIPTEN)
    engine_stage_material(kit-check NAME still SOURCE still.slang)
endif()
engine_stage_diffuse_grid(kit-check)
if(MSVC)
    target_compile_options(kit-check PRIVATE /W4 /utf-8)
endif()
# The lobe check's GPU skinning steps pose the starter robot (requires pnpm install).
find_program(KIT_CHECK_NODE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(robot "${CMAKE_CURRENT_BINARY_DIR}/robot.rig")
add_custom_command(OUTPUT "${robot}"
    COMMAND "${KIT_CHECK_NODE}" "${RAYSYNAPSE_ROOT}/engine/animation/model.mjs" "${starter}/models/robot.glb" "${robot}"
    DEPENDS "${starter}/models/robot.glb" "${RAYSYNAPSE_ROOT}/engine/animation/model.mjs"
            "${RAYSYNAPSE_ROOT}/engine/animation/pack.mjs" "${RAYSYNAPSE_ROOT}/engine/animation/gltf.mjs"
            "${RAYSYNAPSE_ROOT}/engine/assets/pack.mjs"
    COMMENT "Packing the starter robot for kit-check --lobes"
    VERBATIM)
add_custom_target(kit-check-robot DEPENDS "${robot}")
add_dependencies(kit-check kit-check-robot)
if(EMSCRIPTEN)
    target_link_options(kit-check PRIVATE -sALLOW_MEMORY_GROWTH=1 -sENVIRONMENT=web
        -sNO_EXIT_RUNTIME=1 -sMODULARIZE=1 -sEXPORT_ES6=1 --no-entry -sEXPORTED_RUNTIME_METHODS=UTF8ToString
        "SHELL:--preload-file \"${starter}/fonts@/fonts\"" "SHELL:--preload-file \"${robot}@/robot.rig\"")
    set_property(TARGET kit-check APPEND PROPERTY LINK_DEPENDS "${robot}")
    configure_file(index.html "${folder}/index.html" COPYONLY)
else()
    add_custom_command(TARGET kit-check POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
        "${starter}/fonts" "${folder}/fonts" VERBATIM)
    add_custom_command(TARGET kit-check POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${robot}" "${folder}/robot.rig" VERBATIM)
endif()
