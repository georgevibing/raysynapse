cmake_minimum_required(VERSION 3.28)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(SoundWalk LANGUAGES CXX)
set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RaySynapse checkout")
set(RAYSYNAPSE_BUILD_DEVICE ON)
set(RAYSYNAPSE_BUILD_ASSETS ON)
set(RAYSYNAPSE_BUILD_ANIMATION ON)
set(RAYSYNAPSE_BUILD_TEXT ON)
set(RAYSYNAPSE_BUILD_INPUT ON)
set(RAYSYNAPSE_BUILD_SAVE ON)
set(RAYSYNAPSE_BUILD_SOUND ON)
set(BUILD_TESTING OFF)
add_subdirectory("${RAYSYNAPSE_ROOT}/raysynapse" renderer)

# The window, the keyboard and the web page are the starter's. main.cpp and sounds.mjs are this game.
set(starter "${RAYSYNAPSE_ROOT}/examples/starter/template")
set(GAME_TITLE "Sound Walk")
set(GAME_DOWNLOAD "")
set(player "${CMAKE_CURRENT_BINARY_DIR}/player")
set(content "${player}/content")
add_executable(sound-walk main.cpp)
target_compile_features(sound-walk PRIVATE cxx_std_23)
target_compile_definitions(sound-walk PRIVATE GAME_TITLE="${GAME_TITLE}")
target_include_directories(sound-walk PRIVATE "${starter}")
target_link_libraries(sound-walk PRIVATE RaySynapse::device RaySynapse::stage RaySynapse::text RaySynapse::sound RaySynapse::input RaySynapse::save)
set_target_properties(sound-walk PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${player}")
raysynapse_stage_pipeline(sound-walk)
raysynapse_stage_photometric(sound-walk)
raysynapse_stage_output(sound-walk)
raysynapse_stage_hud(sound-walk)
raysynapse_stage_skinning(sound-walk)
raysynapse_stage_bloom(sound-walk) # Quality::bloomPyramid on Medium and High (the starter's raster.hpp).
raysynapse_stage_focus(sound-walk) # raster.hpp asks for it.
raysynapse_stage_contact_shadows(sound-walk) # raster.hpp asks for them at Medium and High.
raysynapse_stage_ray_shadows(sound-walk) # raster.hpp asks for them at High, on Windows cards that can trace.

# The starter's robot, imported by the build.
find_program(WALK_NODE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(files "${content}/robot.rig")
add_custom_command(OUTPUT "${content}/robot.rig"
    COMMAND "${WALK_NODE}" "${RAYSYNAPSE_ROOT}/raysynapse/animation/model.mjs" "${starter}/models/robot.glb" "${content}/robot"
    DEPENDS "${starter}/models/robot.glb" "${RAYSYNAPSE_ROOT}/raysynapse/animation/model.mjs"
    COMMENT "Importing the robot" VERBATIM)
add_custom_command(OUTPUT "${content}/fonts/NotoSans.ttf"
    COMMAND "${CMAKE_COMMAND}" -E copy "${starter}/fonts/NotoSans.ttf" "${content}/fonts/NotoSans.ttf"
    DEPENDS "${starter}/fonts/NotoSans.ttf" COMMENT "Copying the font" VERBATIM)
list(APPEND files "${content}/fonts/NotoSans.ttf")
# The sounds are made from numbers. Two recordings under CC0 come from The Last Coal.
execute_process(COMMAND "${WALK_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/sounds.mjs" --list
    OUTPUT_VARIABLE names OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
set(made)
foreach(name IN LISTS names)
    list(APPEND made "${content}/sounds/${name}.wav")
endforeach()
add_custom_command(OUTPUT ${made}
    COMMAND "${WALK_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/sounds.mjs" "${content}/sounds"
    DEPENDS sounds.mjs "${starter}/../sounds.mjs" COMMENT "Making the sounds" VERBATIM)
list(APPEND files ${made})
foreach(pair IN ITEMS fire:fire score:radio)
    string(REPLACE ":" ";" pair "${pair}")
    list(GET pair 0 from)
    list(GET pair 1 to)
    set(recording "${RAYSYNAPSE_ROOT}/examples/last-coal/audio/${from}.mp3")
    add_custom_command(OUTPUT "${content}/sounds/${to}.mp3"
        COMMAND "${CMAKE_COMMAND}" -E copy "${recording}" "${content}/sounds/${to}.mp3"
        DEPENDS "${recording}" COMMENT "Copying ${to}.mp3" VERBATIM)
    list(APPEND files "${content}/sounds/${to}.mp3")
endforeach()
add_custom_target(sound-walk-content DEPENDS ${files})
add_dependencies(sound-walk sound-walk-content)

if(EMSCRIPTEN)
    target_sources(sound-walk PRIVATE "${starter}/host/web.cpp")
    set_target_properties(sound-walk PROPERTIES OUTPUT_NAME game SUFFIX ".js" CXX_SCAN_FOR_MODULES OFF)
    set_property(TARGET sound-walk APPEND PROPERTY LINK_DEPENDS ${files})
    target_link_options(sound-walk PRIVATE -sMODULARIZE=1 -sEXPORT_ES6=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576
        -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1 -sEXPORTED_RUNTIME_METHODS=UTF8ToString,FS --no-entry)
    foreach(file IN LISTS files)
        cmake_path(RELATIVE_PATH file BASE_DIRECTORY "${player}" OUTPUT_VARIABLE name)
        target_link_options(sound-walk PRIVATE "SHELL:--preload-file \"${file}@/${name}\"")
    endforeach()
    configure_file("${starter}/host/web/index.html" "${player}/index.html" @ONLY)
    configure_file("${starter}/host/web/host.js" "${player}/host.js" COPYONLY)
    configure_file("${starter}/host/web/support.js" "${player}/support.js" COPYONLY)
elseif(WIN32)
    target_sources(sound-walk PRIVATE "${starter}/host/windows.cpp")
    target_compile_definitions(sound-walk PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    target_link_libraries(sound-walk PRIVATE user32)
    if(MSVC)
        target_compile_options(sound-walk PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc)
        target_link_options(sound-walk PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup)
    endif()
else()
    message(FATAL_ERROR "Build on Windows, or for the browser with Emscripten")
endif()
