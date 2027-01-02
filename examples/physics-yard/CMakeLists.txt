cmake_minimum_required(VERSION 3.28)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(PhysicsYard LANGUAGES CXX)
set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RaySynapse checkout")
set(RAYSYNAPSE_BUILD_DEVICE ON)
set(RAYSYNAPSE_BUILD_ASSETS ON)
set(RAYSYNAPSE_BUILD_ANIMATION ON)
set(RAYSYNAPSE_BUILD_TEXT ON)
set(RAYSYNAPSE_BUILD_INPUT ON)
set(RAYSYNAPSE_BUILD_PHYSICS ON)
set(RAYSYNAPSE_BUILD_SAVE ON)
set(BUILD_TESTING OFF)
add_subdirectory("${RAYSYNAPSE_ROOT}/raysynapse" renderer)

# The window, the keyboard and the web page are the starter's. main.cpp, yard.hpp and dummy.mjs are this game.
set(starter "${RAYSYNAPSE_ROOT}/examples/starter/template")
set(GAME_TITLE "Physics Yard")
set(GAME_DOWNLOAD "")
set(player "${CMAKE_CURRENT_BINARY_DIR}/player")
set(content "${player}/content")
add_executable(physics-yard main.cpp)
target_compile_features(physics-yard PRIVATE cxx_std_23)
target_compile_definitions(physics-yard PRIVATE GAME_TITLE="${GAME_TITLE}")
target_include_directories(physics-yard PRIVATE "${starter}")
target_link_libraries(physics-yard PRIVATE RaySynapse::device RaySynapse::stage RaySynapse::text RaySynapse::physics RaySynapse::animation RaySynapse::input RaySynapse::save)
set_target_properties(physics-yard PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${player}")
raysynapse_stage_pipeline(physics-yard)
raysynapse_stage_photometric(physics-yard)
raysynapse_stage_output(physics-yard)
raysynapse_stage_hud(physics-yard)
raysynapse_stage_skinning(physics-yard)
raysynapse_stage_bloom(physics-yard) # Quality::bloomPyramid on Medium and High (the starter's raster.hpp).
raysynapse_stage_focus(physics-yard) # raster.hpp asks for it.
raysynapse_stage_sky(physics-yard) # The clouds behind the yard.
raysynapse_stage_reflections(physics-yard) # The water, at High.
raysynapse_stage_contact_shadows(physics-yard) # raster.hpp asks for them at Medium and High.
raysynapse_stage_ray_shadows(physics-yard) # raster.hpp asks for them at High, on Windows cards that can trace.
raysynapse_stage_debug_draw(physics-yard) # The shapes behind key 4.
cmake_language(DEFER CALL raysynapse_stage_diffuse_grid physics-yard) # Light that bounces, at Medium and High.

# The crash test dummy, made and imported by the build.
find_program(YARD_NODE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(files "${content}/dummy.rig" "${content}/fonts/NotoSans.ttf")
# With so few dummies a browser draws their simpler versions, and clusters would only make the download larger.
set(dummy_options "")
if(EMSCRIPTEN)
    set(dummy_options --no-virtual-geometry)
endif()
add_custom_command(OUTPUT "${content}/dummy.rig"
    COMMAND "${YARD_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/dummy.mjs" "${CMAKE_CURRENT_BINARY_DIR}/dummy.glb"
    COMMAND "${YARD_NODE}" "${RAYSYNAPSE_ROOT}/raysynapse/animation/model.mjs" "${CMAKE_CURRENT_BINARY_DIR}/dummy.glb" "${content}/dummy" ${dummy_options}
    DEPENDS dummy.mjs "${RAYSYNAPSE_ROOT}/raysynapse/animation/model.mjs"
    COMMENT "Making the dummy" VERBATIM)
add_custom_command(OUTPUT "${content}/fonts/NotoSans.ttf"
    COMMAND "${CMAKE_COMMAND}" -E copy "${starter}/fonts/NotoSans.ttf" "${content}/fonts/NotoSans.ttf"
    DEPENDS "${starter}/fonts/NotoSans.ttf" COMMENT "Copying the font" VERBATIM)
add_custom_target(physics-yard-content DEPENDS ${files})
add_dependencies(physics-yard physics-yard-content)

if(EMSCRIPTEN)
    target_sources(physics-yard PRIVATE "${starter}/host/web.cpp")
    set_target_properties(physics-yard PROPERTIES OUTPUT_NAME game SUFFIX ".js" CXX_SCAN_FOR_MODULES OFF)
    set_property(TARGET physics-yard APPEND PROPERTY LINK_DEPENDS ${files})
    target_link_options(physics-yard PRIVATE -sMODULARIZE=1 -sEXPORT_ES6=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576
        -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1 -sEXPORTED_RUNTIME_METHODS=UTF8ToString,FS --no-entry)
    foreach(file IN LISTS files)
        cmake_path(RELATIVE_PATH file BASE_DIRECTORY "${player}" OUTPUT_VARIABLE name)
        target_link_options(physics-yard PRIVATE "SHELL:--preload-file \"${file}@/${name}\"")
    endforeach()
    configure_file("${starter}/host/web/index.html" "${player}/index.html" @ONLY)
    configure_file("${starter}/host/web/host.js" "${player}/host.js" COPYONLY)
    configure_file("${starter}/host/web/support.js" "${player}/support.js" COPYONLY)
elseif(WIN32)
    target_sources(physics-yard PRIVATE "${starter}/host/windows.cpp")
    target_compile_definitions(physics-yard PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    target_link_libraries(physics-yard PRIVATE user32)
    if(MSVC)
        target_compile_options(physics-yard PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc /bigobj)
        target_link_options(physics-yard PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup)
    endif()
else()
    message(FATAL_ERROR "Build on Windows, or for the browser with Emscripten")
endif()
