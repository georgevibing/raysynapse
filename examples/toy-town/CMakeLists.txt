cmake_minimum_required(VERSION 3.28)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(ToyTown LANGUAGES CXX)
set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RaySynapse checkout")
set(RAYSYNAPSE_BUILD_DEVICE ON)
set(RAYSYNAPSE_BUILD_ASSETS ON)
set(RAYSYNAPSE_BUILD_ANIMATION ON)
set(RAYSYNAPSE_BUILD_TEXT ON)
set(RAYSYNAPSE_BUILD_INPUT ON)
set(RAYSYNAPSE_BUILD_NAVIGATION ON)
set(RAYSYNAPSE_BUILD_SAVE ON)
set(BUILD_TESTING OFF)
add_subdirectory("${RAYSYNAPSE_ROOT}/raysynapse" renderer)

# The window, the keyboard and the web page are the starter's. main.cpp and town.hpp are this game.
set(starter "${RAYSYNAPSE_ROOT}/examples/starter/template")
set(GAME_TITLE "Toy Town")
set(GAME_DOWNLOAD "")
set(player "${CMAKE_CURRENT_BINARY_DIR}/player")
set(content "${player}/content")
add_executable(toy-town main.cpp)
target_compile_features(toy-town PRIVATE cxx_std_23)
target_compile_definitions(toy-town PRIVATE GAME_TITLE="${GAME_TITLE}")
target_include_directories(toy-town PRIVATE "${starter}")
target_link_libraries(toy-town PRIVATE RaySynapse::device RaySynapse::stage RaySynapse::text RaySynapse::navigation RaySynapse::input RaySynapse::save)
set_target_properties(toy-town PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${player}")
raysynapse_stage_pipeline(toy-town)
raysynapse_stage_photometric(toy-town)
raysynapse_stage_output(toy-town)
raysynapse_stage_hud(toy-town)
raysynapse_stage_skinning(toy-town)
raysynapse_stage_bloom(toy-town) # Quality::bloomPyramid on Medium and High (the starter's raster.hpp).
raysynapse_stage_focus(toy-town) # raster.hpp asks for it.
raysynapse_stage_sky(toy-town) # The sky behind the houses.
raysynapse_stage_reflections(toy-town) # The river, at High.
raysynapse_stage_contact_shadows(toy-town) # raster.hpp asks for them at Medium and High.
raysynapse_stage_ray_shadows(toy-town) # raster.hpp asks for them at High, on Windows cards that can trace.
cmake_language(DEFER CALL raysynapse_stage_diffuse_grid toy-town) # Light that bounces, at Medium and High.

set(files "${content}/fonts/NotoSans.ttf")
add_custom_command(OUTPUT "${content}/fonts/NotoSans.ttf"
    COMMAND "${CMAKE_COMMAND}" -E copy "${starter}/fonts/NotoSans.ttf" "${content}/fonts/NotoSans.ttf"
    DEPENDS "${starter}/fonts/NotoSans.ttf" COMMENT "Copying the font" VERBATIM)
add_custom_target(toy-town-content DEPENDS ${files})
add_dependencies(toy-town toy-town-content)

if(EMSCRIPTEN)
    target_sources(toy-town PRIVATE "${starter}/host/web.cpp")
    set_target_properties(toy-town PROPERTIES OUTPUT_NAME game SUFFIX ".js" CXX_SCAN_FOR_MODULES OFF)
    set_property(TARGET toy-town APPEND PROPERTY LINK_DEPENDS ${files})
    target_link_options(toy-town PRIVATE -sMODULARIZE=1 -sEXPORT_ES6=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576
        -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1 -sEXPORTED_RUNTIME_METHODS=UTF8ToString,FS --no-entry)
    foreach(file IN LISTS files)
        cmake_path(RELATIVE_PATH file BASE_DIRECTORY "${player}" OUTPUT_VARIABLE name)
        target_link_options(toy-town PRIVATE "SHELL:--preload-file \"${file}@/${name}\"")
    endforeach()
    configure_file("${starter}/host/web/index.html" "${player}/index.html" @ONLY)
    configure_file("${starter}/host/web/host.js" "${player}/host.js" COPYONLY)
    configure_file("${starter}/host/web/support.js" "${player}/support.js" COPYONLY)
elseif(WIN32)
    target_sources(toy-town PRIVATE "${starter}/host/windows.cpp")
    target_compile_definitions(toy-town PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    target_link_libraries(toy-town PRIVATE user32)
    if(MSVC)
        target_compile_options(toy-town PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc)
        target_link_options(toy-town PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup)
    endif()
else()
    message(FATAL_ERROR "Build on Windows, or for the browser with Emscripten")
endif()
