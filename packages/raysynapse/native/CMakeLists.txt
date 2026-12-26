# The renderer as one WebAssembly module with typed bindings, for the npm package, and one more for each optional part.
# Build it with `make npm`. See docs/typescript.md.
cmake_minimum_required(VERSION 3.28)
project(RaySynapsePackage LANGUAGES CXX)
if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "The npm package runs in a browser. Configure it with emcmake, or run make npm")
endif()
cmake_path(ABSOLUTE_PATH CMAKE_CURRENT_SOURCE_DIR BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" OUTPUT_VARIABLE here)
cmake_path(SET root NORMALIZE "${here}/../../..")

# A page downloads this module, so the engine is built for size and linked as a whole. bridge.cpp
# holds the loops over all objects of a frame, which cost 5% more time that way, so it is not.
set(ENGINE_WEB_EXCEPTIONS "-fwasm-exceptions" CACHE STRING "" FORCE)
set(CMAKE_CXX_FLAGS_RELEASE "-Os -DNDEBUG -flto")
set(ENGINE_BUILD_DEVICE ON)
set(ENGINE_BUILD_ASSETS ON)
set(ENGINE_BUILD_ANIMATION ON)
set(ENGINE_BUILD_SOUND ON)
set(ENGINE_BUILD_INPUT ON)
set(ENGINE_BUILD_SAVE ON)
set(ENGINE_BUILD_NAVIGATION ON)
set(ENGINE_BUILD_PHYSICS ON)
set(ENGINE_ASSETS_THIN_FEATURES OFF CACHE BOOL "" FORCE) # Nothing in the package asks for them.
set(BUILD_TESTING OFF)
add_subdirectory("${root}/engine" engine)
set(CMAKE_CXX_FLAGS_RELEASE "-O2 -DNDEBUG -flto")

set(output "${CMAKE_BINARY_DIR}/package")
add_executable(raysynapse bridge.cpp cameras.cpp profiler.cpp scenery.cpp)
set_source_files_properties(cameras.cpp profiler.cpp scenery.cpp PROPERTIES COMPILE_OPTIONS -Os) # They run once a frame.
target_compile_features(raysynapse PRIVATE cxx_std_23)
target_compile_options(raysynapse PRIVATE -Wall -Wextra)
target_link_libraries(raysynapse PRIVATE engine::assets-stream engine::device engine::stage embind)
set_target_properties(raysynapse PROPERTIES SUFFIX ".js" CXX_SCAN_FOR_MODULES OFF RUNTIME_OUTPUT_DIRECTORY "${output}")
# No dynamic execution, so the package works under a content security policy without unsafe-eval.
target_link_options(raysynapse PRIVATE -sMODULARIZE=1 -sEXPORT_ES6=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576
    -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1 -sDYNAMIC_EXECUTION=0 --closure 1
    -sEXPORTED_FUNCTIONS=_malloc,_free -sEXPORTED_RUNTIME_METHODS=specialHTMLTargets,HEAPU8,HEAP32,HEAPU32,HEAPF32,HEAPF64,getExceptionMessage,decrementExceptionRefcount,stackSave,stackRestore
    --no-entry)

# A page without sound downloads nothing of this one, and a page with sound alone nothing of the other.
# The same holds for the others. Pathfinding and physics also run in a worker.
function(small_module name memory methods where)
    add_executable(raysynapse-${name} ${name}.cpp)
    set_source_files_properties(${name}.cpp PROPERTIES COMPILE_OPTIONS -Os)
    target_compile_features(raysynapse-${name} PRIVATE cxx_std_23)
    target_compile_options(raysynapse-${name} PRIVATE -Wall -Wextra)
    target_link_libraries(raysynapse-${name} PRIVATE engine::${name} embind)
    set_target_properties(raysynapse-${name} PROPERTIES SUFFIX ".js" CXX_SCAN_FOR_MODULES OFF RUNTIME_OUTPUT_DIRECTORY "${output}")
    target_link_options(raysynapse-${name} PRIVATE -sMODULARIZE=1 -sEXPORT_ES6=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=262144 -sINITIAL_MEMORY=${memory}
        -sENVIRONMENT=${where} -sNO_EXIT_RUNTIME=1 -sDYNAMIC_EXECUTION=0 --closure 1
        -sEXPORTED_FUNCTIONS=_malloc,_free -sEXPORTED_RUNTIME_METHODS=${methods}HEAPU8,HEAP32,HEAPU32,HEAPF32,HEAPF64,getExceptionMessage,decrementExceptionRefcount,stackSave,stackRestore
        --no-entry)
endfunction()
small_module(sound 4MB "" web)
small_module(input 1MB "specialHTMLTargets," web)
small_module(save 1MB "" web)
small_module(navigation 4MB "" web,worker)
small_module(physics 16MB "" web,worker)
target_link_libraries(raysynapse-physics PRIVATE engine::animation) # Characters that fall.
small_module(animation 1MB "" web,worker)
add_library(engine-particles INTERFACE)
add_library(engine::particles ALIAS engine-particles)
target_link_libraries(engine-particles INTERFACE engine::render)
target_include_directories(engine-particles INTERFACE "${root}")
small_module(particles 1MB "" web)

# Shader programs stay outside the module, in one file for each group of settings. The library
# fetches the groups that the chosen quality draws with. src/shaders.ts names the same groups.
find_program(NODE_EXECUTABLE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(packer "${here}/../pack-shaders.mjs")
set(lists "${CMAKE_BINARY_DIR}/shader-lists")
set(groups)
function(shader_group name)
    set(files)
    set(cameras)
    foreach(target IN LISTS ARGN)
        get_target_property(programs ${target} FILES)
        add_dependencies(shader-programs ${target})
        list(APPEND files ${programs})
    endforeach()
    foreach(file IN LISTS files)
        get_property(recipe GLOBAL PROPERTY "ENGINE_GRID_${file}")
        if(recipe)
            list(APPEND cameras "${file}")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES files)
    list(JOIN files "\n" text)
    file(GENERATE OUTPUT "${lists}/${name}.txt" CONTENT "${text}\n")
    set_property(GLOBAL APPEND PROPERTY PACKAGE_SHADER_FILES ${files})
    # Quality::diffuseGrid draws with one more variant of every camera program in use.
    if(cameras)
        _engine_camera_variants(GRID package-grid-${name} grid- -DDIFFUSE_GRID=1 ${cameras})
        get_target_property(variants package-grid-${name} FILES)
        add_dependencies(shader-programs package-grid-${name})
        list(JOIN variants "\n" text)
        file(GENERATE OUTPUT "${lists}/grid-${name}.txt" CONTENT "${text}\n")
        set_property(GLOBAL APPEND PROPERTY PACKAGE_SHADER_FILES ${variants})
    endif()
endfunction()
add_custom_target(shader-programs)
# The program for layers of ground is built for a player of its own, which nobody makes.
file(CONFIGURE OUTPUT ground.cpp CONTENT "int main() {}\n")
add_executable(ground EXCLUDE_FROM_ALL "${CMAKE_CURRENT_BINARY_DIR}/ground.cpp")
engine_stage_terrain_layers(ground)
shader_group(base engine-pipeline-shaders engine-photometric-shaders engine-output-shaders
             engine-bloom-shaders engine-focus-shaders engine-sky-shaders engine-skinning-shaders)
shader_group(lobes engine-lobe-shaders)
shader_group(scatter engine-scatter-shaders)
shader_group(reflections engine-reflection-shaders)
shader_group(fog engine-fog-shaders)
shader_group(open-sky engine-open-sky-shaders)
shader_group(weather engine-weather-shaders)
shader_group(outlines engine-outline-shaders)
shader_group(debug engine-debug-draw-shaders)
shader_group(fire engine-volume-shaders)
shader_group(ground ground-material-terrain_layers)
shader_group(hidden engine-occlusion-culling-shaders engine-depth-pyramid-shaders)
shader_group(clusters engine-virtual-geometry-shaders)
shader_group(occlusion engine-ambient-occlusion-shaders)
shader_group(contact engine-contact-shadow-shaders)
shader_group(probes engine-grid-shaders)
shader_group(indirect engine-indirect-shaders)
shader_group(filters engine-page-filter-shaders)
shader_group(refinement engine-photometric-shaders-refinement)
shader_group(cutouts engine-physical-cutout-shaders)
shader_group(motion engine-differential-motion-shaders)
shader_group(joint engine-joint-filtering-shaders)
get_property(programs GLOBAL PROPERTY PACKAGE_SHADER_FILES)
list(REMOVE_DUPLICATES programs)
set(stamp "${CMAKE_BINARY_DIR}/shaders.stamp")
add_custom_command(OUTPUT "${stamp}"
    COMMAND "${NODE_EXECUTABLE}" "${packer}" "${lists}" "${output}/shaders"
    COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
    DEPENDS ${programs} "${packer}" COMMENT "Packing shader programs" VERBATIM)
add_custom_target(package-shaders ALL DEPENDS "${stamp}")
add_dependencies(package-shaders shader-programs)
