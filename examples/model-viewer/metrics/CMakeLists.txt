cmake_minimum_required(VERSION 3.28)
project(RaySynapseViewerMetrics LANGUAGES CXX)
option(VIEWER_METRICS "Compile the isolated model viewer hardware experiment" OFF)
if(NOT VIEWER_METRICS)
    message(FATAL_ERROR "Configure the dedicated viewer test with -DVIEWER_METRICS=ON")
endif()
set(RAYSYNAPSE_ROOT "" CACHE PATH "Full path to source under test")
set(engine "${RAYSYNAPSE_ROOT}/raysynapse")
set(viewer "${RAYSYNAPSE_ROOT}/examples/model-viewer")
set(RAYSYNAPSE_BUILD_DEVICE ON)
set(RAYSYNAPSE_BUILD_ANIMATION ON)
set(RAYSYNAPSE_BUILD_ASSETS ON)
set(BUILD_TESTING OFF)
add_subdirectory("${engine}" raysynapse)

set(stage "${CMAKE_CURRENT_BINARY_DIR}/player")
file(MAKE_DIRECTORY "${stage}")
add_executable(viewer-metrics viewer-metrics.cpp)
target_compile_definitions(viewer-metrics PRIVATE MODEL_VIEWER_METRICS=1)
target_link_libraries(viewer-metrics PRIVATE RaySynapse::device RaySynapse::assets RaySynapse::animation)
set_target_properties(viewer-metrics PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${stage}")

# Distinguish worktree builds by content even before changes are committed.
file(GLOB_RECURSE inputs CONFIGURE_DEPENDS
    "${engine}/*.cpp" "${engine}/*.hpp" "${engine}/*.slang" "${engine}/*.wgsl"
    "${engine}/*.h" "${engine}/*.cmake" "${engine}/CMakeLists.txt" "${engine}/sample/benchmark.js"
    "${viewer}/*.hpp" "${viewer}/main.cpp" "${viewer}/CMakeLists.txt" "${viewer}/web/*.mjs" "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/CMakeLists.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/*.mjs" "${CMAKE_CURRENT_SOURCE_DIR}/index.html")
list(SORT inputs)
set(manifest "")
foreach(input IN LISTS inputs)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${input}")
    file(SHA256 "${input}" hash)
    file(RELATIVE_PATH rel "${stage}" "${input}")
    string(APPEND manifest "${hash} ${rel}\n")
endforeach()
file(CONFIGURE OUTPUT "${stage}/sources.sha256" CONTENT "${manifest}" @ONLY)
raysynapse_stage_pipeline(viewer-metrics)
raysynapse_stage_photometric(viewer-metrics)
raysynapse_stage_lobes(viewer-metrics) # Glass, cloth and brushed metal cost at four samples.

if(EMSCRIPTEN)
    set_target_properties(viewer-metrics PROPERTIES OUTPUT_NAME "perf" SUFFIX ".js")
    target_link_options(viewer-metrics PRIVATE
        -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createPerf
        -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576 -sENVIRONMENT=web
        -sEXPORTED_RUNTIME_METHODS=FS,UTF8ToString
        -sNO_EXIT_RUNTIME=1 --no-entry)
    file(READ "${engine}/sample/benchmark.js" js)
    configure_file(queue-trace.mjs "${stage}/queue-trace.mjs" COPYONLY)
    file(CONFIGURE OUTPUT "${stage}/probes.mjs" CONTENT "${js}
export { timingProbe, trackPayload };" @ONLY)
    configure_file(web.mjs "${stage}/web.mjs" COPYONLY)
    configure_file(index.html "${stage}/index.html" COPYONLY)
elseif(WIN32)
    target_compile_definitions(raysynapse-device PUBLIC RAYSYNAPSE_STUDIO_BENCHMARK=1)
    target_compile_definitions(viewer-metrics PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    target_link_libraries(viewer-metrics PRIVATE user32)
    if(MSVC)
        target_compile_options(viewer-metrics PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /EHsc)
    endif()
endif()
