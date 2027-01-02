cmake_minimum_required(VERSION 3.28)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(Hills LANGUAGES CXX)
set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RaySynapse checkout")
set(RAYSYNAPSE_BUILD_DEVICE ON)
set(RAYSYNAPSE_BUILD_ASSETS ON)
set(RAYSYNAPSE_BUILD_ANIMATION ON)
set(RAYSYNAPSE_BUILD_TEXT ON)
set(RAYSYNAPSE_BUILD_INPUT ON)
set(RAYSYNAPSE_BUILD_SAVE ON)
set(BUILD_TESTING OFF)
add_subdirectory("${RAYSYNAPSE_ROOT}/raysynapse" renderer)

# The window, the keyboard and the web page are the starter's. main.cpp, ground.hpp and ram.hpp are this game.
set(starter "${RAYSYNAPSE_ROOT}/examples/starter/template")
set(GAME_TITLE "Hills")
set(GAME_DOWNLOAD "")
set(player "${CMAKE_CURRENT_BINARY_DIR}/player")
set(content "${player}/content")
add_executable(hills main.cpp)
target_compile_features(hills PRIVATE cxx_std_23)
target_compile_definitions(hills PRIVATE GAME_TITLE="${GAME_TITLE}")
target_include_directories(hills PRIVATE "${starter}")
target_link_libraries(hills PRIVATE RaySynapse::device RaySynapse::stage RaySynapse::text RaySynapse::input RaySynapse::save)
set_target_properties(hills PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${player}")
raysynapse_stage_pipeline(hills)
raysynapse_stage_photometric(hills)
raysynapse_stage_output(hills)
raysynapse_stage_hud(hills)
raysynapse_stage_skinning(hills)
raysynapse_stage_bloom(hills) # Quality::bloomPyramid on Medium and High (the starter's raster.hpp).
raysynapse_stage_focus(hills) # raster.hpp asks for it.
raysynapse_stage_contact_shadows(hills) # raster.hpp asks for them at Medium and High.
raysynapse_stage_ray_shadows(hills) # raster.hpp asks for them at High, on Windows cards that can trace.
raysynapse_stage_terrain_layers(hills) # Textured ground layers (Pipeline::setTerrainLayers).
raysynapse_stage_lobes(hills) # HILLS=glass: the glass pane. HILLS=ram: wool, eyes, horn and paint.
raysynapse_stage_scatter(hills) # HILLS=ram: light that spreads under skin at Medium and High.

# The starter's robot, imported by the build.
find_program(HILLS_NODE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(files "${content}/robot.rig" "${content}/fonts/NotoSans.ttf")
add_custom_command(OUTPUT "${content}/robot.rig"
    COMMAND "${HILLS_NODE}" "${RAYSYNAPSE_ROOT}/raysynapse/animation/model.mjs" "${starter}/models/robot.glb" "${content}/robot"
    DEPENDS "${starter}/models/robot.glb" "${RAYSYNAPSE_ROOT}/raysynapse/animation/model.mjs"
    COMMENT "Importing the robot" VERBATIM)
add_custom_command(OUTPUT "${content}/fonts/NotoSans.ttf"
    COMMAND "${CMAKE_COMMAND}" -E copy "${starter}/fonts/NotoSans.ttf" "${content}/fonts/NotoSans.ttf"
    DEPENDS "${starter}/fonts/NotoSans.ttf" COMMENT "Copying the font" VERBATIM)
add_custom_target(hills-content DEPENDS ${files})
add_dependencies(hills hills-content)

if(EMSCRIPTEN)
    target_sources(hills PRIVATE "${starter}/host/web.cpp")
    set_target_properties(hills PROPERTIES OUTPUT_NAME game SUFFIX ".js" CXX_SCAN_FOR_MODULES OFF)
    set_property(TARGET hills APPEND PROPERTY LINK_DEPENDS ${files})
    target_link_options(hills PRIVATE -sMODULARIZE=1 -sEXPORT_ES6=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576
        -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1 -sEXPORTED_RUNTIME_METHODS=UTF8ToString,FS --no-entry)
    foreach(file IN LISTS files)
        cmake_path(RELATIVE_PATH file BASE_DIRECTORY "${player}" OUTPUT_VARIABLE name)
        target_link_options(hills PRIVATE "SHELL:--preload-file \"${file}@/${name}\"")
    endforeach()
    configure_file("${starter}/host/web/index.html" "${player}/index.html" @ONLY)
    configure_file("${starter}/host/web/host.js" "${player}/host.js" COPYONLY)
    configure_file("${starter}/host/web/support.js" "${player}/support.js" COPYONLY)
elseif(WIN32)
    target_sources(hills PRIVATE "${starter}/host/windows.cpp")
    target_compile_definitions(hills PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    target_link_libraries(hills PRIVATE user32)
    if(MSVC)
        target_compile_options(hills PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc)
        target_link_options(hills PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup)
    endif()
else()
    message(FATAL_ERROR "Build on Windows, or for the browser with Emscripten")
endif()
