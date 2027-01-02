cmake_minimum_required(VERSION 3.28)
project(WorldFlights LANGUAGES CXX)

# The three worlds on the front page, and Salt Flats beside them. Windows builds one worlds.exe with all of them on Direct3D 12.
# Emscripten builds one WebGPU program for each, so a visitor downloads one world only.
# Add a world with one line here and a folder that has scene.hpp and world.cmake. See world.hpp.
set(WORLDS_ONLY "" CACHE STRING "Build only the worlds with these ids")
set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RaySynapse checkout")
if(NOT EMSCRIPTEN AND NOT WIN32)
    message(FATAL_ERROR "Build on Windows, or for the browser with Emscripten")
endif()
set(RAYSYNAPSE_BUILD_DEVICE ON)
set(RAYSYNAPSE_BUILD_ASSETS ON)
set(RAYSYNAPSE_BUILD_ANIMATION ON)
set(RAYSYNAPSE_BUILD_MATERIALS ON)
set(BUILD_TESTING OFF)
# Packs hold textures that every GPU can read after a short conversion at load time.
set(RAYSYNAPSE_BASIS_TRANSCODER ON)
# The smaller kind of exceptions. It takes a sixth off each program, and every browser with WebGPU runs it.
set(RAYSYNAPSE_WEB_EXCEPTIONS "-fwasm-exceptions" CACHE STRING "How the browser players throw")
add_subdirectory("${RAYSYNAPSE_ROOT}/raysynapse" renderer)

find_program(WORLDS_NODE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
if(NOT EXISTS "${RAYSYNAPSE_ROOT}/node_modules/@gltf-transform/core")
    message(FATAL_ERROR "The model compiler is not installed. Run once in ${RAYSYNAPSE_ROOT}: pnpm install --frozen-lockfile")
endif()
set(player "${CMAKE_CURRENT_BINARY_DIR}/player")
file(GLOB compiler CONFIGURE_DEPENDS "${RAYSYNAPSE_ROOT}/raysynapse/assets/*.mjs" "${RAYSYNAPSE_ROOT}/raysynapse/animation/model*.mjs")

# Everything a player needs from the engine, whichever world it draws. For world.cmake.
function(world_program target)
    target_compile_features(${target} PRIVATE cxx_std_23)
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/${target}")
    target_link_libraries(${target} PRIVATE RaySynapse::render RaySynapse::assets RaySynapse::materials RaySynapse::device RaySynapse::stage)
    raysynapse_stage_pipeline(${target})
    raysynapse_stage_photometric(${target})
    raysynapse_stage_output(${target})
    raysynapse_stage_bloom(${target})
    raysynapse_stage_focus(${target})
    raysynapse_stage_fog(${target})
    raysynapse_stage_reflections(${target})
    raysynapse_stage_ambient_occlusion(${target})
endfunction()
# world_model(NAME FILE.glb [arguments]) compiles a model into content file NAME. The worlds hold their frame rate
# with detail levels, and clusters would make the download of Fjord a third longer.
function(world_model name source)
    cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${WORLD_SOURCE}" NORMALIZE)
    add_custom_command(OUTPUT "${WORLD_CONTENT}/${name}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${WORLD_CONTENT}"
        COMMAND "${WORLDS_NODE}" "${RAYSYNAPSE_ROOT}/raysynapse/animation/model.mjs" "${source}" "${WORLD_CONTENT}/${name}" --no-virtual-geometry ${ARGN}
        DEPENDS "${source}" ${compiler} COMMENT "Compiling ${name}" VERBATIM)
    set_property(TARGET ${WORLD_TARGET} APPEND PROPERTY WORLD_FILES "${WORLD_CONTENT}/${name}")
endfunction()
# world_file(NAME FILE) copies a file that is ready to use. A FILE.gz is unpacked.
function(world_file name source)
    cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${WORLD_SOURCE}" NORMALIZE)
    set(copy "${CMAKE_COMMAND}" -E copy)
    if(source MATCHES "[.]gz$")
        set(copy "${WORLDS_NODE}" -e "fs.writeFileSync(process.argv[2], zlib.gunzipSync(fs.readFileSync(process.argv[1])))")
    endif()
    add_custom_command(OUTPUT "${WORLD_CONTENT}/${name}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${WORLD_CONTENT}"
        COMMAND ${copy} "${source}" "${WORLD_CONTENT}/${name}"
        DEPENDS "${source}" COMMENT "Copying ${name}" VERBATIM)
    set_property(TARGET ${WORLD_TARGET} APPEND PROPERTY WORLD_FILES "${WORLD_CONTENT}/${name}")
endfunction()

set(programs)
if(WIN32 AND NOT EMSCRIPTEN)
    add_executable(worlds main.cpp)
    list(APPEND programs worlds)
    world_program(worlds)
    target_compile_definitions(worlds PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    target_link_libraries(worlds PRIVATE user32)
    set_target_properties(worlds PROPERTIES RUNTIME_OUTPUT_DIRECTORY "$<1:${player}>")
    if(MSVC)
        target_compile_options(worlds PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc /bigobj)
    endif()
endif()
macro(world id folder)
    if(NOT WORLDS_ONLY OR "${id}" IN_LIST WORLDS_ONLY)
        set(WORLD_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/${folder}")
        if(EMSCRIPTEN)
            set(WORLD_TARGET "world-${id}")
            add_executable(${WORLD_TARGET} main.cpp)
            list(APPEND programs ${WORLD_TARGET})
            world_program(${WORLD_TARGET})
            set_target_properties(${WORLD_TARGET} PROPERTIES OUTPUT_NAME world SUFFIX ".js" CXX_SCAN_FOR_MODULES OFF
                RUNTIME_OUTPUT_DIRECTORY "$<1:${player}/${id}>")
        else()
            set(WORLD_TARGET worlds)
        endif()
        set(WORLD_CONTENT "${CMAKE_CURRENT_BINARY_DIR}/content/${id}")
        file(MAKE_DIRECTORY "${WORLD_CONTENT}")
        set_property(TARGET ${WORLD_TARGET} APPEND PROPERTY WORLD_LIST "${id}|${folder}")
        include("${WORLD_SOURCE}/world.cmake")
    endif()
endmacro()

world(choir choir)
world(heliopause heliopause)
world(meridian fjord)
world(flats flats)

foreach(target IN LISTS programs)
    # Vertex light that a world baked. It comes after every shader of every world.
    get_target_property(baked ${target} WORLD_BAKED)
    if(baked)
        raysynapse_stage_baked_light(${target})
    endif()
    # The list of worlds in this program.
    get_target_property(list ${target} WORLD_LIST)
    get_target_property(files ${target} WORLD_FILES)
    set(includes "")
    set(entries "")
    foreach(entry IN LISTS list)
        string(REPLACE "|" ";" entry "${entry}")
        list(GET entry 0 id)
        list(GET entry 1 folder)
        string(APPEND includes "#include \"${folder}/scene.hpp\"\n")
        string(APPEND entries "    {\"${id}\", &${id}::make},\n")
    endforeach()
    file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${target}/worlds.inc" CONTENT
"// Made by CMakeLists.txt.
@includes@struct Entry { const char *id; worlds::Make make; };
constexpr Entry entries[]{
@entries@};
" @ONLY)
    if(files)
        add_custom_target(${target}-content DEPENDS ${files})
        add_dependencies(${target} ${target}-content)
        set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS ${files})
    endif()
    if(EMSCRIPTEN)
        target_link_options(${target} PRIVATE -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createPlayer
            -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576 -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1
            -sEXPORTED_RUNTIME_METHODS=UTF8ToString,stringToNewUTF8,HEAPF64 --no-entry)
        if(files)
            target_link_options(${target} PRIVATE "SHELL:--preload-file \"${CMAKE_CURRENT_BINARY_DIR}/content/${id}@/content/${id}\"")
        endif()
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${WORLDS_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/shrink.mjs" "${player}/${id}/world.data" VERBATIM)
        set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shrink.mjs" "${CMAKE_CURRENT_SOURCE_DIR}/unpack.mjs")
    else()
        add_custom_command(TARGET ${target} POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
            "${CMAKE_CURRENT_BINARY_DIR}/content" "${player}/content" VERBATIM)
    endif()
endforeach()

if(EMSCRIPTEN)
    # The page side. Automatic quality is the starter's.
    set(page "${CMAKE_CURRENT_SOURCE_DIR}/player.mjs" "${CMAKE_CURRENT_SOURCE_DIR}/unpack.mjs"
        "${RAYSYNAPSE_ROOT}/examples/starter/template/host/web/support.js"
        "${CMAKE_CURRENT_SOURCE_DIR}/index.html")
    add_custom_target(worlds-page ALL
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${player}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${page} "${player}" VERBATIM)
endif()
