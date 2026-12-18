cmake_minimum_required(VERSION 3.28)
project(TidalRelay LANGUAGES CXX)

# Tidal Relay. Windows builds orbit.exe on D3D12, Emscripten builds the WebGPU
# page and any other host builds only the CPU tests. No assets are needed.
set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RaySynapse checkout")
if(EMSCRIPTEN OR WIN32)
    set(ENGINE_BUILD_DEVICE ON)
endif()
# The tide gardens and Quality::materialMaps need this in the device library.
set(ENGINE_MATERIAL_MAPS ON)
set(BUILD_TESTING OFF)
add_subdirectory("${RAYSYNAPSE_ROOT}/engine" renderer)

if(EMSCRIPTEN OR WIN32)
    set(player "${CMAKE_CURRENT_BINARY_DIR}/player")
    add_executable(orbit main.cpp)
    target_link_libraries(orbit PRIVATE engine::render engine::device)
    target_compile_features(orbit PRIVATE cxx_std_23)
    set_target_properties(orbit PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${player}"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${player}"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${player}"
        RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${player}"
        RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${player}")
    engine_stage_pipeline(orbit)
    engine_stage_photometric(orbit)
    engine_stage_hud(orbit)
endif()

if(EMSCRIPTEN)
    set_target_properties(orbit PROPERTIES SUFFIX ".js" CXX_SCAN_FOR_MODULES OFF)
    target_link_options(orbit PRIVATE -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createOrbit
        -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576 -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1
        -sEXPORTED_RUNTIME_METHODS=UTF8ToString --no-entry)
    add_custom_target(orbit-ui ALL COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/web" "${player}" VERBATIM)
    add_dependencies(orbit orbit-ui)
elseif(WIN32)
    target_compile_definitions(orbit PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    target_link_libraries(orbit PRIVATE user32 psapi)
    if(MSVC)
        target_compile_options(orbit PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc)
    endif()
endif()

# Rules, procedural art and pools. Links no device library and needs no GPU.
if(NOT EMSCRIPTEN)
    enable_testing()
    add_executable(orbit-tests tests.cpp)
    target_link_libraries(orbit-tests PRIVATE engine::render)
    target_compile_features(orbit-tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_definitions(orbit-tests PRIVATE NOMINMAX)
        target_compile_options(orbit-tests PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc)
    endif()
    add_test(NAME orbit-tests COMMAND orbit-tests)
endif()
