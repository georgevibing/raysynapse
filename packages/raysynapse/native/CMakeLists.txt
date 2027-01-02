# The renderer as one WebAssembly module with typed bindings, for the npm package, and one more for each optional part.
# Build it with `make npm`. See docs/typescript.md.
cmake_minimum_required(VERSION 3.28)
project(RaySynapsePackage LANGUAGES CXX)
if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "The npm package runs in a browser. Configure it with emcmake, or run make npm")
endif()
cmake_path(ABSOLUTE_PATH CMAKE_CURRENT_SOURCE_DIR BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" OUTPUT_VARIABLE here)
cmake_path(SET root NORMALIZE "${here}/../../..")

# A page downloads this module, so the engine is optimised for size, with link-time optimisation. bridge.cpp has the
# loops over all objects of a frame, which take 5% longer with -Os, so it uses -O2.
set(RAYSYNAPSE_WEB_EXCEPTIONS "-fwasm-exceptions" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_RELEASE "-Os -DNDEBUG -flto")
set(RAYSYNAPSE_BUILD_DEVICE ON)
set(RAYSYNAPSE_BUILD_ASSETS ON)
set(RAYSYNAPSE_BUILD_ANIMATION ON)
set(RAYSYNAPSE_BUILD_SOUND ON)
set(RAYSYNAPSE_BUILD_INPUT ON)
set(RAYSYNAPSE_BUILD_SAVE ON)
set(RAYSYNAPSE_BUILD_NAVIGATION ON)
set(RAYSYNAPSE_BUILD_PHYSICS ON)
set(RAYSYNAPSE_ASSETS_THIN_FEATURES OFF CACHE BOOL "" FORCE) # The package does not use them.
set(BUILD_TESTING OFF)
add_subdirectory("${root}/raysynapse" raysynapse)
set(CMAKE_CXX_FLAGS_RELEASE "-O2 -DNDEBUG -flto")

set(output "${CMAKE_BINARY_DIR}/package")
add_executable(raysynapse bridge.cpp cameras.cpp living.cpp profiler.cpp scenery.cpp)
set_source_files_properties(cameras.cpp living.cpp profiler.cpp scenery.cpp PROPERTIES COMPILE_OPTIONS -Os) # They run once a frame.
target_compile_features(raysynapse PRIVATE cxx_std_23)
target_compile_options(raysynapse PRIVATE -Wall -Wextra)
target_link_libraries(raysynapse PRIVATE RaySynapse::assets-stream RaySynapse::device RaySynapse::stage embind)
set_target_properties(raysynapse PROPERTIES SUFFIX ".js" CXX_SCAN_FOR_MODULES OFF RUNTIME_OUTPUT_DIRECTORY "${output}")
# No dynamic execution, so the package works under a content security policy without unsafe-eval.
target_link_options(raysynapse PRIVATE -sMODULARIZE=1 -sEXPORT_ES6=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576
    -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1 -sDYNAMIC_EXECUTION=0 --closure 1
    -sEXPORTED_FUNCTIONS=_malloc,_free -sEXPORTED_RUNTIME_METHODS=specialHTMLTargets,HEAPU8,HEAP32,HEAPU32,HEAPF32,HEAPF64,getExceptionMessage,decrementExceptionRefcount,stackSave,stackRestore
    --no-entry
    "SHELL:-Wl,--undefined=raysynapse_sky -Wl,--undefined=raysynapse_weather -Wl,--undefined=raysynapse_upscaling") # One renderer module; optional programs still download only when requested.

# Each optional feature is a module of its own, so a page downloads only what it imports. `where` lists the
# environments: pathfinding, physics and animation also run in a worker.
function(small_module name memory methods where)
    add_executable(package-${name} ${name}.cpp) # raysynapse-${name} is the library.
    set_source_files_properties(${name}.cpp PROPERTIES COMPILE_OPTIONS -Os)
    target_compile_features(package-${name} PRIVATE cxx_std_23)
    target_compile_options(package-${name} PRIVATE -Wall -Wextra)
    target_link_libraries(package-${name} PRIVATE RaySynapse::${name} embind)
    set_target_properties(package-${name} PROPERTIES OUTPUT_NAME raysynapse-${name} SUFFIX ".js" CXX_SCAN_FOR_MODULES OFF RUNTIME_OUTPUT_DIRECTORY "${output}")
    target_link_options(package-${name} PRIVATE -sMODULARIZE=1 -sEXPORT_ES6=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=262144 -sINITIAL_MEMORY=${memory}
        -sENVIRONMENT=${where} -sNO_EXIT_RUNTIME=1 -sDYNAMIC_EXECUTION=0 --closure 1
        -sEXPORTED_FUNCTIONS=_malloc,_free -sEXPORTED_RUNTIME_METHODS=${methods}HEAPU8,HEAP32,HEAPU32,HEAPF32,HEAPF64,getExceptionMessage,decrementExceptionRefcount,stackSave,stackRestore
        --no-entry)
endfunction()
small_module(sound 4MB "" web)
small_module(input 1MB "specialHTMLTargets," web)
small_module(save 1MB "" web)
small_module(navigation 4MB "" web,worker)
small_module(physics 16MB "" web,worker)
target_link_libraries(package-physics PRIVATE RaySynapse::animation) # For ragdolls.
small_module(animation 1MB "" web,worker)
add_library(raysynapse-particles INTERFACE)
add_library(RaySynapse::particles ALIAS raysynapse-particles)
target_link_libraries(raysynapse-particles INTERFACE RaySynapse::render)
target_include_directories(raysynapse-particles INTERFACE "${root}")
small_module(particles 1MB "" web)

# Shader programs stay outside the module, in one file for each group of settings. The library
# fetches the groups that the chosen quality draws with. src/shaders.ts names the same groups.
find_program(NODE_EXECUTABLE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(packer "${here}/../pack-shaders.mjs")
include("${here}/shader-groups.cmake")
get_property(programs GLOBAL PROPERTY PACKAGE_SHADER_FILES)
list(REMOVE_DUPLICATES programs)
get_property(groups GLOBAL PROPERTY PACKAGE_SHADER_GROUPS)
set(groupLists)
foreach(group IN LISTS groups)
    list(APPEND groupLists "${lists}/${group}.txt")
endforeach()
set(stamp "${CMAKE_BINARY_DIR}/shaders.stamp")
add_custom_command(OUTPUT "${stamp}"
    COMMAND "${NODE_EXECUTABLE}" "${packer}" "${lists}" "${output}/shaders" "${output}/shader-names.json"
    COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
    DEPENDS ${programs} ${groupLists} "${packer}" "${here}/shader-groups.cmake" "${CMAKE_CURRENT_LIST_FILE}"
    COMMENT "Packing shader programs" VERBATIM)
add_custom_target(package-shaders ALL DEPENDS "${stamp}")
add_dependencies(package-shaders shader-programs)

# Compile recipes for the surface shaders of a game, read by `npx raysynapse shaders`. A minimal shader is staged, but
# not built, for each combination of capabilities, and the programs that raysynapse_stage_material asks for are written to a
# file. A new program of the engine therefore needs no change here. Each line is combination|file|source|entry
# point|stage|options, or combination|file|text for a marker file beside the programs. <own> is the folder of
# host-material.slang, which includes the shader.
set(recipes "")
foreach(mix RANGE 15)
    set(can)
    set(options)
    set(body "")
    set(more "")
    math(EXPR discards "${mix} & 1")
    math(EXPR behind "${mix} & 2")
    math(EXPR vertex "${mix} & 4")
    math(EXPR lobes "${mix} & 8")
    if(discards)
        list(APPEND can discards)
        string(APPEND body " discard;")
    endif()
    if(behind)
        list(APPEND can behind)
        string(APPEND body " s.color = behind().color;")
    endif()
    if(vertex)
        list(APPEND can vertex)
        list(APPEND options VERTEX)
        set(more "void materialVertex(MaterialVertexInput i, inout MaterialVertex v) {}\n")
    endif()
    if(lobes)
        list(APPEND can lobes)
        list(APPEND options LOBES)
    endif()
    set(player "own-${mix}")
    set(folder "${CMAKE_CURRENT_BINARY_DIR}/${player}")
    file(CONFIGURE OUTPUT "${folder}/own.slang" CONTENT "void materialSurface(MaterialInput i, inout MaterialSurface s) {${body} }\nfloat3 materialColor(MaterialInput i, MaterialSurface s, float3 view, float3 lit) { return lit; }\n${more}" @ONLY)
    add_executable(${player} EXCLUDE_FROM_ALL "${CMAKE_CURRENT_BINARY_DIR}/ground.cpp")
    raysynapse_stage_material(${player} NAME own SOURCE "${folder}/own.slang" OCCLUSION FILTERS soft compact hard ${options})
    get_target_property(files ${player}-material-own FILES)
    set(cameras)
    foreach(file IN LISTS files)
        get_property(recipe GLOBAL PROPERTY "RAYSYNAPSE_GRID_${file}")
        if(recipe)
            list(APPEND cameras "${file}")
        endif()
    endforeach()
    _raysynapse_camera_variants(GRID ${player}-grid ${cameras})
    get_target_property(variants ${player}-grid FILES)
    list(JOIN can "+" can)
    foreach(file IN LISTS files variants)
        get_property(recipe GLOBAL PROPERTY "RAYSYNAPSE_RECIPE_${file}")
        cmake_path(GET file FILENAME program)
        if(recipe)
            list(POP_FRONT recipe name source entry stage)
            cmake_path(RELATIVE_PATH source BASE_DIRECTORY "${root}")
            list(JOIN recipe " " recipe)
            string(REPLACE "${CMAKE_CURRENT_BINARY_DIR}/${player}-materials/own" "<own>" recipe "${recipe}")
            # Always compile with WEATHER, so that one program serves pages with and without an open sky.
            get_property(air GLOBAL PROPERTY "RAYSYNAPSE_WEATHER_${file}")
            if(air)
                string(APPEND recipe " -DWEATHER=1")
            endif()
            string(APPEND recipes "${can}|${program}|${source}|${entry}|${stage}|${recipe}\n")
        else()
            file(READ "${file}" text)
            string(STRIP "${text}" text)
            string(APPEND recipes "${can}|${program}|${text}\n")
        endif()
    endforeach()
endforeach()
file(MAKE_DIRECTORY "${output}")
file(CONFIGURE OUTPUT "${output}/shader-recipes.txt" CONTENT "${recipes}" @ONLY)
