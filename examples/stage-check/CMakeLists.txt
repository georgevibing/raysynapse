cmake_minimum_required(VERSION 3.28)
project(StageCheck LANGUAGES CXX)
set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RaySynapse checkout")
set(RAYSYNAPSE_BUILD_DEVICE ON)
set(RAYSYNAPSE_BUILD_ASSETS ON)
set(RAYSYNAPSE_BUILD_ANIMATION ON)
set(BUILD_TESTING OFF)
add_subdirectory("${RAYSYNAPSE_ROOT}/raysynapse" renderer)

set(folder "${CMAKE_CURRENT_BINARY_DIR}/player")
add_executable(stage-check main.cpp)
set_target_properties(stage-check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${folder}")
target_link_libraries(stage-check PRIVATE RaySynapse::device RaySynapse::stage)
raysynapse_stage_forward(stage-check)
raysynapse_stage_pipeline(stage-check)
raysynapse_stage_photometric(stage-check)
raysynapse_stage_skinning(stage-check)
if(MSVC)
    target_compile_options(stage-check PRIVATE /W4 /utf-8)
endif()

# The animated model is the engine's own small rig fixture.
find_program(STAGE_CHECK_NODE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(rig "${CMAKE_CURRENT_BINARY_DIR}/ribbon.rig")
add_custom_command(OUTPUT "${rig}"
    COMMAND "${STAGE_CHECK_NODE}" "${RAYSYNAPSE_ROOT}/raysynapse/animation/ribbon.mjs" "${rig}"
    DEPENDS "${RAYSYNAPSE_ROOT}/raysynapse/animation/ribbon.mjs" "${RAYSYNAPSE_ROOT}/raysynapse/animation/pack.mjs"
            "${RAYSYNAPSE_ROOT}/raysynapse/assets/pack.mjs"
    COMMENT "Packing the animated fixture"
    VERBATIM)
add_custom_target(stage-check-rig DEPENDS "${rig}")
add_dependencies(stage-check stage-check-rig)
if(EMSCRIPTEN)
    target_link_options(stage-check PRIVATE -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576 -sENVIRONMENT=web
        -sNO_EXIT_RUNTIME=1 -sMODULARIZE=1 -sEXPORT_ES6=1 --no-entry
        "SHELL:--preload-file \"${rig}@/ribbon.rig\"")
    set_property(TARGET stage-check APPEND PROPERTY LINK_DEPENDS "${rig}")
    configure_file(index.html "${folder}/index.html" COPYONLY)
else()
    add_custom_command(TARGET stage-check POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${rig}" "${folder}/ribbon.rig" VERBATIM)
endif()

option(STAGE_CHECK_GAME "Build Signal Crossing with the animated starter robot (requires pnpm install)" OFF)
if(STAGE_CHECK_GAME)
    target_compile_definitions(stage-check PRIVATE STAGE_CHECK_GAME=1)
    set(courier "${CMAKE_CURRENT_BINARY_DIR}/courier.rig")
    set(robot "${RAYSYNAPSE_ROOT}/examples/starter/template/models/robot.glb")
    set(compiler "${RAYSYNAPSE_ROOT}/raysynapse/animation/model.mjs")
    add_custom_command(OUTPUT "${courier}"
        COMMAND "${STAGE_CHECK_NODE}" "${compiler}" "${robot}" "${courier}"
        DEPENDS "${robot}" "${compiler}" "${RAYSYNAPSE_ROOT}/raysynapse/animation/pack.mjs"
                "${RAYSYNAPSE_ROOT}/raysynapse/animation/gltf.mjs" "${RAYSYNAPSE_ROOT}/raysynapse/assets/pack.mjs"
        COMMENT "Packing Signal Crossing's courier"
        VERBATIM)
    add_custom_target(stage-check-courier DEPENDS "${courier}")
    add_dependencies(stage-check stage-check-courier)
    if(EMSCRIPTEN)
        target_link_options(stage-check PRIVATE "SHELL:--preload-file \"${courier}@/courier.rig\"")
        set_property(TARGET stage-check APPEND PROPERTY LINK_DEPENDS "${courier}")
    else()
        add_custom_command(TARGET stage-check POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${courier}" "${folder}/courier.rig" VERBATIM)
    endif()
endif()
