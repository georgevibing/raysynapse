cmake_minimum_required(VERSION 3.28)
project(NightShift LANGUAGES CXX)

# Night Shift player. Windows builds a native D3D12 executable. An Emscripten
# toolchain builds the WebGPU page. Both read the Night Line station pack that
# examples/night-line/build.mjs compiles. Pass its absolute path in STATION_PACK.
set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RaySynapse checkout")
set(STATION_PACK "" CACHE FILEPATH "Absolute path to night-line.pack from examples/night-line/build.mjs")

if(STATION_PACK STREQUAL "")
    message(FATAL_ERROR "Set -DSTATION_PACK=<absolute path to night-line.pack>. "
        "Build it with: node examples/night-line/build.mjs --out out/night-line")
endif()
cmake_path(IS_ABSOLUTE STATION_PACK pack_is_absolute)
if(NOT pack_is_absolute)
    message(FATAL_ERROR "STATION_PACK must be absolute. Received ${STATION_PACK}")
endif()
if(NOT EXISTS "${STATION_PACK}" OR IS_DIRECTORY "${STATION_PACK}")
    message(FATAL_ERROR "Missing station pack ${STATION_PACK}. "
        "Run: node examples/night-line/build.mjs --out out/night-line")
endif()
if(NOT EMSCRIPTEN AND NOT WIN32)
    message(FATAL_ERROR "Night Shift runs on Windows D3D12 or in a browser. Use emcmake for the WebGPU page.")
endif()

set(ENGINE_BUILD_DEVICE ON)
set(ENGINE_BUILD_ASSETS ON)
set(ENGINE_BUILD_ANIMATION ON)
set(BUILD_TESTING OFF)
add_subdirectory("${RAYSYNAPSE_ROOT}/engine" renderer)

set(player "${CMAKE_CURRENT_BINARY_DIR}/player")
add_executable(game main.cpp)
target_link_libraries(game PRIVATE engine::render engine::animation engine::assets engine::device)
target_compile_features(game PRIVATE cxx_std_23)
set_target_properties(game PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${player}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${player}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${player}"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${player}"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${player}")
engine_stage_forward(game)

if(EMSCRIPTEN)
    # Classic script with a global Module, as in the engine studio, so the page
    # installs Module.preinitializedWebGPUDevice before the runtime starts.
    set_target_properties(game PROPERTIES SUFFIX ".js" CXX_SCAN_FOR_MODULES OFF)
    target_link_options(game PRIVATE
        -sALLOW_MEMORY_GROWTH=1 -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1 --no-entry
        -sEXPORTED_RUNTIME_METHODS=UTF8ToString
        "SHELL:--preload-file \"${STATION_PACK}@/night-line.pack\"")
    set_property(TARGET game APPEND PROPERTY LINK_DEPENDS "${STATION_PACK}")
    foreach(asset index.html game.mjs input.mjs)
        configure_file("${asset}" "${player}/${asset}" COPYONLY)
    endforeach()
else()
    target_compile_definitions(game PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    target_link_libraries(game PRIVATE user32)
    if(MSVC)
        target_compile_options(game PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc)
    endif()
    # Copy the pack beside the executable whenever the source pack changes.
    set(staged_pack "${player}/night-line.pack")
    add_custom_command(OUTPUT "${staged_pack}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${player}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${STATION_PACK}" "${staged_pack}"
        DEPENDS "${STATION_PACK}"
        COMMENT "Staging the Night Line station pack"
        VERBATIM)
    add_custom_target(game-pack DEPENDS "${staged_pack}")
    add_dependencies(game game-pack)
endif()

# Native play contract. The executable stays outside the shipped player folder
# and reads the station pack from argv[1].
if(WIN32 AND NOT EMSCRIPTEN)
    enable_testing()
    add_executable(game-play-tests play-tests.cpp)
    target_link_libraries(game-play-tests PRIVATE
        engine::render engine::animation engine::assets engine::device user32)
    target_compile_features(game-play-tests PRIVATE cxx_std_23)
    target_compile_definitions(game-play-tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    if(MSVC)
        target_compile_options(game-play-tests PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc)
    endif()
    add_test(NAME game-play-tests COMMAND game-play-tests "${STATION_PACK}")
endif()
