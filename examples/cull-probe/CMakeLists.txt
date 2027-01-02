cmake_minimum_required(VERSION 3.28)
project(CullProbe LANGUAGES CXX)

set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "Directory containing raysynapse")
set(RAYSYNAPSE_BUILD_DEVICE ON)
set(BUILD_TESTING OFF)
add_subdirectory("${RAYSYNAPSE_ROOT}/raysynapse" renderer)

set(output "${CMAKE_CURRENT_BINARY_DIR}/player")
if(EMSCRIPTEN)
    add_executable(cull-probe web.cpp)
    set_target_properties(cull-probe PROPERTIES SUFFIX ".js" CXX_SCAN_FOR_MODULES OFF)
    target_link_options(cull-probe PRIVATE -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createCullProbe
        -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576 -sENVIRONMENT=web -sEXPORTED_RUNTIME_METHODS=UTF8ToString
        -sNO_EXIT_RUNTIME=1 -sFORCE_FILESYSTEM=1 --no-entry)
    add_custom_target(cull-probe-page ALL COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/web" "${output}" VERBATIM)
    add_dependencies(cull-probe cull-probe-page)
elseif(WIN32)
    add_executable(cull-probe windows.cpp)
    target_compile_definitions(cull-probe PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    if(MSVC)
        target_compile_options(cull-probe PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /EHsc)
    endif()
    enable_testing()
    add_test(NAME cull-probe COMMAND cull-probe "${CMAKE_CURRENT_BINARY_DIR}/captures")
else()
    message(FATAL_ERROR "Use the Windows or Emscripten target")
endif()
set_target_properties(cull-probe PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${output}" RUNTIME_OUTPUT_DIRECTORY_RELEASE "${output}")
target_link_libraries(cull-probe PRIVATE RaySynapse::device)
raysynapse_stage_forward(cull-probe)
raysynapse_stage_culling(cull-probe)
