cmake_minimum_required(VERSION 3.28)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(Fires LANGUAGES CXX)
set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RaySynapse checkout")
set(RAYSYNAPSE_BUILD_DEVICE ON)
set(RAYSYNAPSE_BUILD_ASSETS ON)
set(RAYSYNAPSE_BUILD_ANIMATION ON)
set(RAYSYNAPSE_BUILD_TEXT ON)
set(RAYSYNAPSE_BUILD_INPUT ON)
set(RAYSYNAPSE_BUILD_SAVE ON)
set(BUILD_TESTING OFF)
add_subdirectory("${RAYSYNAPSE_ROOT}/raysynapse" renderer)
option(FIRES_COST "Print the GPU time of scripted runs on Windows" OFF)
if(FIRES_COST AND NOT EMSCRIPTEN)
    target_compile_definitions(raysynapse-device PUBLIC RAYSYNAPSE_STUDIO_BENCHMARK=1)
endif()

# The window, the keyboard and the web page are the starter's. main.cpp and places.hpp are this example.
set(starter "${RAYSYNAPSE_ROOT}/examples/starter/template")
set(GAME_TITLE "Fires")
set(GAME_DOWNLOAD "")
set(player "${CMAKE_CURRENT_BINARY_DIR}/player")
set(font "${player}/content/fonts/NotoSans.ttf")
add_executable(fires main.cpp)
target_compile_features(fires PRIVATE cxx_std_23)
target_compile_definitions(fires PRIVATE GAME_TITLE="${GAME_TITLE}")
target_include_directories(fires PRIVATE "${starter}")
target_link_libraries(fires PRIVATE RaySynapse::device RaySynapse::stage RaySynapse::text RaySynapse::input RaySynapse::save)
set_target_properties(fires PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${player}")
raysynapse_stage_pipeline(fires)
raysynapse_stage_photometric(fires)
raysynapse_stage_output(fires)
raysynapse_stage_hud(fires)
raysynapse_stage_bloom(fires)
raysynapse_stage_focus(fires) # raster.hpp asks for it.
raysynapse_stage_contact_shadows(fires) # raster.hpp asks for them at Medium and High.
raysynapse_stage_ray_shadows(fires) # raster.hpp asks for them at High, on Windows cards that can trace.
raysynapse_stage_fog(fires)         # FIRES=fog.
raysynapse_stage_reflections(fires) # The wet ground of the yard.
raysynapse_stage_lobes(fires)       # FIRES=glass.
raysynapse_stage_volumes(fires)     # Quality::volumes: the fires and their smoke.

add_custom_command(OUTPUT "${font}"
    COMMAND "${CMAKE_COMMAND}" -E copy "${starter}/fonts/NotoSans.ttf" "${font}"
    DEPENDS "${starter}/fonts/NotoSans.ttf" COMMENT "Copying the font" VERBATIM)
add_custom_target(fires-content DEPENDS "${font}")
add_dependencies(fires fires-content)

if(EMSCRIPTEN)
    target_sources(fires PRIVATE "${starter}/host/web.cpp")
    set_target_properties(fires PROPERTIES OUTPUT_NAME game SUFFIX ".js" CXX_SCAN_FOR_MODULES OFF)
    set_property(TARGET fires APPEND PROPERTY LINK_DEPENDS "${font}")
    target_link_options(fires PRIVATE -sMODULARIZE=1 -sEXPORT_ES6=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576
        -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1 -sEXPORTED_RUNTIME_METHODS=UTF8ToString,FS --no-entry
        "SHELL:--preload-file \"${font}@/content/fonts/NotoSans.ttf\"")
    configure_file("${starter}/host/web/index.html" "${player}/index.html" @ONLY)
    configure_file("${starter}/host/web/host.js" "${player}/host.js" COPYONLY)
    configure_file("${starter}/host/web/support.js" "${player}/support.js" COPYONLY)
elseif(WIN32)
    target_sources(fires PRIVATE "${starter}/host/windows.cpp")
    target_compile_definitions(fires PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    target_link_libraries(fires PRIVATE user32)
    if(MSVC)
        target_compile_options(fires PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc)
        target_link_options(fires PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup)
    endif()
else()
    message(FATAL_ERROR "Build on Windows, or for the browser with Emscripten")
endif()
