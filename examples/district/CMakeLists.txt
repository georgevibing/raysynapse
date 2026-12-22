cmake_minimum_required(VERSION 3.28)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
project(District LANGUAGES CXX)
set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RaySynapse checkout")
set(DISTRICT_TEXTURES "fast" CACHE STRING "Texture packing mode: fast or compressed")
if(NOT DISTRICT_TEXTURES STREQUAL "fast" AND NOT DISTRICT_TEXTURES STREQUAL "compressed")
    message(FATAL_ERROR "Unknown DISTRICT_TEXTURES=\"${DISTRICT_TEXTURES}\". Use fast or compressed.")
endif()
set(ENGINE_BUILD_DEVICE ON)
set(ENGINE_BUILD_ASSETS ON)
set(ENGINE_BUILD_ANIMATION ON)
set(ENGINE_BUILD_TEXT ON)
set(_district_basis_cache "${ENGINE_BASIS_CACHE_DIR}")
if(NOT _district_basis_cache AND DEFINED ENV{RAYSYNAPSE_BASIS_DIR} AND NOT "$ENV{RAYSYNAPSE_BASIS_DIR}" STREQUAL "")
    set(_district_basis_cache "$ENV{RAYSYNAPSE_BASIS_DIR}")
endif()
if(NOT _district_basis_cache AND EXISTS "${RAYSYNAPSE_ROOT}/out/tools/basis-1.50.0.2/transcoder/basisu_transcoder.cpp")
    set(_district_basis_cache "${RAYSYNAPSE_ROOT}/out/tools/basis-1.50.0.2")
endif()
if(DISTRICT_TEXTURES STREQUAL "compressed" OR (_district_basis_cache AND EXISTS "${_district_basis_cache}/transcoder/basisu_transcoder.cpp"))
    set(_district_want_transcoder ON)
else()
    set(_district_want_transcoder OFF)
endif()
if(NOT DEFINED ENGINE_BASIS_TRANSCODER)
    set(_DISTRICT_TRANSCODER_AUTO ON CACHE INTERNAL "")
    set(ENGINE_BASIS_TRANSCODER ${_district_want_transcoder} CACHE BOOL "Enable optional pinned Basis Universal transcoder for runtime UASTC textures" FORCE)
elseif(_DISTRICT_TRANSCODER_AUTO AND (NOT DISTRICT_TEXTURES STREQUAL "${_DISTRICT_LAST_TEXTURES}" OR NOT _district_basis_cache STREQUAL "${_DISTRICT_LAST_BASIS_CACHE}"))
    set(ENGINE_BASIS_TRANSCODER ${_district_want_transcoder} CACHE BOOL "Enable optional pinned Basis Universal transcoder for runtime UASTC textures" FORCE)
elseif(NOT DEFINED _DISTRICT_TRANSCODER_AUTO)
    set(_DISTRICT_TRANSCODER_AUTO OFF CACHE INTERNAL "")
endif()
set(_DISTRICT_LAST_TEXTURES "${DISTRICT_TEXTURES}" CACHE INTERNAL "")
set(_DISTRICT_LAST_BASIS_CACHE "${_district_basis_cache}" CACHE INTERNAL "")
if(DISTRICT_TEXTURES STREQUAL "compressed" AND NOT ENGINE_BASIS_TRANSCODER)
    message(FATAL_ERROR "DISTRICT_TEXTURES=compressed requires ENGINE_BASIS_TRANSCODER=ON. Reconfigure with -DENGINE_BASIS_TRANSCODER=ON or use -DDISTRICT_TEXTURES=fast.")
endif()
set(BUILD_TESTING OFF)
add_subdirectory("${RAYSYNAPSE_ROOT}/engine" renderer)

# The window, the keyboard and the web page are the starter's. Only main.cpp is this level.
set(starter "${RAYSYNAPSE_ROOT}/examples/starter/template")
set(DISTRICT_BLOCKS 5) # Different blocks. The level repeats them, and loads each lot on its own.
set(GAME_TITLE "District")
set(GAME_DOWNLOAD "")
set(player "${CMAKE_CURRENT_BINARY_DIR}/player")
set(content "${player}/content")
add_executable(district main.cpp)
target_compile_features(district PRIVATE cxx_std_23)
target_compile_definitions(district PRIVATE GAME_TITLE="${GAME_TITLE}" DISTRICT_BLOCKS=${DISTRICT_BLOCKS})
target_include_directories(district PRIVATE "${starter}")
target_link_libraries(district PRIVATE engine::device engine::stage engine::text engine::assets-stream)
set_target_properties(district PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${player}")
engine_stage_pipeline(district)
engine_stage_photometric(district)
engine_stage_output(district) # Quality::outputPass: automatic exposure.
engine_stage_fog(district) # DISTRICT=fog: volumetric fog.
engine_stage_reflections(district) # DISTRICT=wet: screen-space reflections.
engine_stage_indirect_light(district) # DISTRICT=bounce, combinable with wet.
engine_stage_bloom(district) # Quality::bloomPyramid.
engine_stage_hud(district)
engine_stage_skinning(district)
engine_stage_diffuse_grid(district) # DISTRICT=probes. Last: it covers every camera above.

# Content is made by the build: city blocks, and the starter's robot with texture coordinates.
find_program(DISTRICT_NODE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(made "${CMAKE_CURRENT_BINARY_DIR}/made")
set(files "${content}/robot.rig" "${content}/fonts/NotoSans.ttf")
set(blocks)
math(EXPR last "${DISTRICT_BLOCKS} - 1")
foreach(index RANGE ${last})
    list(APPEND blocks "${content}/blocks/block-${index}.pack")
endforeach()
add_custom_command(OUTPUT ${blocks}
    COMMAND "${DISTRICT_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/blocks.mjs" "${content}/blocks" ${DISTRICT_BLOCKS} --textures "${DISTRICT_TEXTURES}"
    DEPENDS blocks.mjs "${RAYSYNAPSE_ROOT}/engine/assets/pack.mjs"
    COMMENT "Making the city blocks" VERBATIM)
add_custom_command(OUTPUT "${content}/robot.rig"
    COMMAND "${DISTRICT_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/dress.mjs" "${starter}/models/robot.glb" "${made}/robot.glb"
    COMMAND "${DISTRICT_NODE}" "${RAYSYNAPSE_ROOT}/engine/animation/model.mjs" "${made}/robot.glb" "${content}/robot" --textures "${DISTRICT_TEXTURES}"
    DEPENDS dress.mjs "${starter}/models/robot.glb" "${RAYSYNAPSE_ROOT}/engine/animation/model.mjs"
    COMMENT "Importing the robot" VERBATIM)
add_custom_command(OUTPUT "${content}/fonts/NotoSans.ttf"
    COMMAND "${CMAKE_COMMAND}" -E copy "${starter}/fonts/NotoSans.ttf" "${content}/fonts/NotoSans.ttf"
    DEPENDS "${starter}/fonts/NotoSans.ttf" COMMENT "Copying the font" VERBATIM)
list(APPEND files ${blocks})
add_custom_target(district-content DEPENDS ${files})
add_dependencies(district district-content)

if(EMSCRIPTEN)
    target_sources(district PRIVATE "${starter}/host/web.cpp")
    set_target_properties(district PROPERTIES OUTPUT_NAME game SUFFIX ".js" CXX_SCAN_FOR_MODULES OFF)
    set_property(TARGET district APPEND PROPERTY LINK_DEPENDS ${files})
    target_link_options(district PRIVATE -sMODULARIZE=1 -sEXPORT_ES6=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576
        -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1 -sEXPORTED_RUNTIME_METHODS=UTF8ToString,FS --no-entry)
    foreach(file IN LISTS files)
        cmake_path(RELATIVE_PATH file BASE_DIRECTORY "${player}" OUTPUT_VARIABLE name)
        target_link_options(district PRIVATE "SHELL:--preload-file \"${file}@/${name}\"")
    endforeach()
    configure_file("${starter}/host/web/index.html" "${player}/index.html" @ONLY)
    configure_file("${starter}/host/web/host.js" "${player}/host.js" COPYONLY)
    configure_file("${starter}/host/web/support.js" "${player}/support.js" COPYONLY)
elseif(WIN32)
    target_sources(district PRIVATE "${starter}/host/windows.cpp")
    target_compile_definitions(district PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    target_link_libraries(district PRIVATE user32)
    if(MSVC)
        target_compile_options(district PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc)
        target_link_options(district PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup)
    endif()
else()
    message(FATAL_ERROR "Build on Windows, or for the browser with Emscripten")
endif()
