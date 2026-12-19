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

option(GAME_GPU_PROBE "Allow serialized D3D12 Pipeline timestamp measurements" OFF)
if(GAME_GPU_PROBE AND NOT EMSCRIPTEN)
    target_compile_definitions(engine-device PUBLIC ENGINE_STUDIO_BENCHMARK=1)
endif()

set(player "${CMAKE_CURRENT_BINARY_DIR}/player")
# Precomputed swatches live in the player, with no external image decoder or
# change to the Night Line pack. Regenerate the initializer only on changes.
option(GAME_SURFACES "Use the generated Night Shift surface swatches" ON)
option(GAME_BAKE_WEB_SURFACES "Stage finished colour maps before web linking" ON)
set(GAME_KEEP_SPLIT_TARGETS AUTO CACHE STRING "Pipeline layouts at startup: AUTO for small Windows views, ON or OFF")
set_property(CACHE GAME_KEEP_SPLIT_TARGETS PROPERTY STRINGS AUTO ON OFF)
add_library(game-surfaces INTERFACE)
if(GAME_KEEP_SPLIT_TARGETS STREQUAL "AUTO")
    if(WIN32 AND NOT EMSCRIPTEN)
        target_compile_definitions(game-surfaces INTERFACE SHIFT_AUTO_SPLIT_TARGETS=1)
    endif()
elseif(GAME_KEEP_SPLIT_TARGETS)
    target_compile_definitions(game-surfaces INTERFACE SHIFT_KEEP_SPLIT_TARGETS=1)
endif()
if(GAME_SURFACES)
    set(swatches "${CMAKE_CURRENT_SOURCE_DIR}/surfaces.bin")
    if(EMSCRIPTEN AND GAME_BAKE_WEB_SURFACES)
        target_compile_definitions(game-surfaces INTERFACE SHIFT_BAKED_SURFACES=1)
    else()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${swatches}")
        file(READ "${swatches}" pixels HEX)
        string(REGEX REPLACE "(..)(..)(..)(..)" "0x\\1,0x\\2,0x\\3,0x\\4,\n" pixels "${pixels}")
        file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/swatches/shift-surfaces.inc" CONTENT "${pixels}")
        target_include_directories(game-surfaces INTERFACE "${CMAKE_CURRENT_BINARY_DIR}/swatches")
    endif()
    target_compile_definitions(game-surfaces INTERFACE SHIFT_SURFACES=1)
endif()
add_executable(game main.cpp)
target_link_libraries(game PRIVATE game-surfaces)
target_link_libraries(game PRIVATE engine::render engine::animation engine::assets engine::device)
target_compile_features(game PRIVATE cxx_std_23)
set_target_properties(game PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${player}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${player}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${player}"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${player}"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${player}")
engine_stage_forward(game)
engine_stage_pipeline(game)
engine_stage_photometric(game)
engine_stage_page_filters(game)

if(EMSCRIPTEN)
    find_program(GAME_NODE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
    set(web_pack "${STATION_PACK}")
    if(GAME_SURFACES AND GAME_BAKE_WEB_SURFACES)
        set(bake "${CMAKE_CURRENT_SOURCE_DIR}/bake-surfaces.mjs")
        # A different source path can point to an older pack. Use a distinct output.
        string(SHA256 pack_key "${STATION_PACK}")
        string(SUBSTRING "${pack_key}" 0 16 pack_key)
        set(web_pack "${CMAKE_CURRENT_BINARY_DIR}/station-${pack_key}.pack")
        add_custom_command(OUTPUT "${web_pack}"
            COMMAND "${GAME_NODE}" "${bake}" "${STATION_PACK}" "${swatches}" "${web_pack}"
            DEPENDS "${STATION_PACK}" "${swatches}" "${bake}" "${CMAKE_CURRENT_SOURCE_DIR}/station.mjs"
            COMMENT "Preparing the web station with finished colour maps"
            VERBATIM)
        add_custom_target(web-station DEPENDS "${web_pack}")
        add_dependencies(game web-station)
    endif()
    # Classic script with a global Module, as in the engine studio, so the page
    # installs Module.preinitializedWebGPUDevice before the runtime starts.
    set_target_properties(game PROPERTIES SUFFIX ".js" CXX_SCAN_FOR_MODULES OFF)
    target_link_options(game PRIVATE
        -sALLOW_MEMORY_GROWTH=1 -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1 --no-entry
        -sEXPORTED_RUNTIME_METHODS=UTF8ToString
        "SHELL:--preload-file \"${web_pack}@/night-line.pack\"")
    set_property(TARGET game APPEND PROPERTY LINK_DEPENDS "${web_pack}")
    set_property(TARGET game APPEND PROPERTY LINK_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/compress.mjs" "${CMAKE_CURRENT_SOURCE_DIR}/station.mjs")
    add_custom_command(TARGET game POST_BUILD
        COMMAND "${GAME_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/compress.mjs" "${player}/game.data"
        VERBATIM)
    foreach(asset index.html game.mjs input.mjs station.mjs)
        configure_file("${asset}" "${player}/${asset}" COPYONLY)
    endforeach()
else()
    target_compile_definitions(game PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    target_link_libraries(game PRIVATE user32)
    # Windows takes a program called game.exe for a known game and starts its Game Bar,
    # which can hold up the window for its first twelve seconds.
    set_target_properties(game PROPERTIES OUTPUT_NAME night-shift)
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
    target_link_libraries(game-play-tests PRIVATE game-surfaces)
    target_link_libraries(game-play-tests PRIVATE
        engine::render engine::animation engine::assets engine::device user32)
    target_compile_features(game-play-tests PRIVATE cxx_std_23)
    target_compile_definitions(game-play-tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    if(MSVC)
        target_compile_options(game-play-tests PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc)
    endif()
    add_test(NAME game-play-tests COMMAND game-play-tests "${STATION_PACK}")
endif()
