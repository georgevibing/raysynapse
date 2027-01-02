# The image profiles of tests/pictures in one WebGPU page. Each source is compiled unchanged, with its `main`
# renamed. Each profile has its own shader file, so a missing raysynapse_stage call fails here as it does in a game. See
# tests/webgpu-profile.mjs.
if(NOT RAYSYNAPSE_WEB_EXCEPTIONS STREQUAL "-fwasm-exceptions")
    # A profile waits inside main. A browser cannot suspend the script frames of -fexceptions.
    message(FATAL_ERROR "RAYSYNAPSE_WEB_PROFILES needs -DRAYSYNAPSE_WEB_EXCEPTIONS=-fwasm-exceptions")
endif()
find_program(RAYSYNAPSE_NODE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(RAYSYNAPSE_WEB_PROFILE_FOLDER "${CMAKE_CURRENT_BINARY_DIR}/profiles")
set(RAYSYNAPSE_WEB_PROFILE_SOURCE "${CMAKE_CURRENT_LIST_DIR}")
add_executable(raysynapse-web-profiles EXCLUDE_FROM_ALL webgpu/profiles/profiles.cpp)
target_link_libraries(raysynapse-web-profiles PRIVATE RaySynapse::device)
target_compile_definitions(raysynapse-web-profiles PRIVATE RAYSYNAPSE_WEB_PROFILES=1)
set_target_properties(raysynapse-web-profiles PROPERTIES
    CXX_SCAN_FOR_MODULES OFF
    OUTPUT_NAME profiles
    RUNTIME_OUTPUT_DIRECTORY "${RAYSYNAPSE_WEB_PROFILE_FOLDER}")
target_link_options(raysynapse-web-profiles PRIVATE -O1 -sJSPI=1 -sJSPI_EXPORTS=raysynapse_web_profile -sMODULARIZE=1 -sEXPORT_ES6=1
    -sENVIRONMENT=web -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=4GB -sSTACK_SIZE=4MB -sFORCE_FILESYSTEM=1 -sEXIT_RUNTIME=0
    -sINCOMING_MODULE_JS_API=canvas,print,printErr,locateFile
    -sEXPORTED_RUNTIME_METHODS=ccall,FS --no-entry
    "SHELL:-Wl,--undefined=raysynapse_sky" "SHELL:-Wl,--undefined=raysynapse_weather" "SHELL:-Wl,--undefined=raysynapse_upscaling")
add_custom_command(TARGET raysynapse-web-profiles POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${RAYSYNAPSE_WEB_PROFILE_SOURCE}/index.html" "${RAYSYNAPSE_WEB_PROFILE_FOLDER}/index.html"
    VERBATIM)
set_property(TARGET raysynapse-web-profiles APPEND PROPERTY LINK_DEPENDS "${RAYSYNAPSE_WEB_PROFILE_SOURCE}/index.html")

function(_raysynapse_web_profile name source)
    set(target raysynapse-vulkan-${name})
    string(MAKE_C_IDENTIFIER "raysynapse_profile_${name}" entry)
    add_library(${target} STATIC EXCLUDE_FROM_ALL ${source})
    set_property(TARGET ${target} PROPERTY CXX_SCAN_FOR_MODULES OFF)
    target_link_libraries(${target} PRIVATE RaySynapse::device)
    target_compile_definitions(${target} PRIVATE main=${entry} RAYSYNAPSE_WEB_PROFILES=1)
    target_sources(raysynapse-web-profiles PRIVATE $<TARGET_OBJECTS:${target}>)
    set_property(GLOBAL APPEND PROPERTY RAYSYNAPSE_WEB_PROFILE_NAMES "${name}")
    set_property(GLOBAL APPEND PROPERTY RAYSYNAPSE_WEB_PROFILE_ENTRIES "${entry}")
    # Collects everything the stage calls link into this target, in copy order. The archive itself is never built.
    set(folder "${RAYSYNAPSE_WEB_PROFILE_FOLDER}/${name}")
    set(inputs "$<TARGET_PROPERTY:${target},LINK_DEPENDS>")
    file(GENERATE OUTPUT "${folder}/inputs.txt" CONTENT "$<JOIN:${inputs},\n>\n")
    add_custom_command(OUTPUT "${folder}/shaders.json"
        COMMAND "${RAYSYNAPSE_NODE}" "${RAYSYNAPSE_WEB_PROFILE_SOURCE}/pack.mjs" "${folder}/inputs.txt" "${folder}"
        DEPENDS "${inputs}" "${folder}/inputs.txt" "${RAYSYNAPSE_WEB_PROFILE_SOURCE}/pack.mjs" VERBATIM)
    add_custom_target(raysynapse-web-profile-${name} DEPENDS "${folder}/shaders.json")
    add_dependencies(raysynapse-web-profiles raysynapse-web-profile-${name})
endfunction()

# The table that profiles.cpp searches.
function(_raysynapse_web_profile_list)
    get_property(names GLOBAL PROPERTY RAYSYNAPSE_WEB_PROFILE_NAMES)
    get_property(entries GLOBAL PROPERTY RAYSYNAPSE_WEB_PROFILE_ENTRIES)
    set(text "struct Profile {\n    const char* name;\n    int (*entry)(int, char**);\n};\n")
    set(rows "")
    foreach(name entry IN ZIP_LISTS names entries)
        string(APPEND text "int ${entry}(int, char**);\n")
        string(APPEND rows "    {\"${name}\", ${entry}},\n")
    endforeach()
    string(APPEND text "extern const Profile raysynapseWebProfiles[] = {\n${rows}    {nullptr, nullptr},\n};\n")
    file(GENERATE OUTPUT "${RAYSYNAPSE_WEB_PROFILE_FOLDER}/table.cpp" CONTENT "${text}")
    target_sources(raysynapse-web-profiles PRIVATE "${RAYSYNAPSE_WEB_PROFILE_FOLDER}/table.cpp")
endfunction()
cmake_language(DEFER CALL _raysynapse_web_profile_list)
