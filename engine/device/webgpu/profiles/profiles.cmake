# The image profiles of tests/pictures in one WebGPU page. Every source compiles as it is, with a name
# of its own in place of `main`. Its shaders go into one file per profile, so a missing engine_stage call
# shows here as it does in a game. See tests/webgpu-profile.mjs.
if(NOT ENGINE_WEB_EXCEPTIONS STREQUAL "-fwasm-exceptions")
    # A profile waits inside main. A browser cannot suspend the script frames of -fexceptions.
    message(FATAL_ERROR "ENGINE_WEB_PROFILES needs -DENGINE_WEB_EXCEPTIONS=-fwasm-exceptions")
endif()
find_program(ENGINE_NODE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(ENGINE_WEB_PROFILE_FOLDER "${CMAKE_CURRENT_BINARY_DIR}/profiles")
set(ENGINE_WEB_PROFILE_SOURCE "${CMAKE_CURRENT_LIST_DIR}")
add_executable(engine-web-profiles EXCLUDE_FROM_ALL webgpu/profiles/profiles.cpp)
target_link_libraries(engine-web-profiles PRIVATE engine::device)
target_compile_definitions(engine-web-profiles PRIVATE ENGINE_WEB_PROFILES=1)
set_target_properties(engine-web-profiles PROPERTIES
    CXX_SCAN_FOR_MODULES OFF
    OUTPUT_NAME profiles
    RUNTIME_OUTPUT_DIRECTORY "${ENGINE_WEB_PROFILE_FOLDER}")
target_link_options(engine-web-profiles PRIVATE -O1 -sJSPI=1 -sJSPI_EXPORTS=engine_web_profile -sMODULARIZE=1 -sEXPORT_ES6=1
    -sENVIRONMENT=web -sALLOW_MEMORY_GROWTH=1 -sMAXIMUM_MEMORY=4GB -sSTACK_SIZE=4MB -sFORCE_FILESYSTEM=1 -sEXIT_RUNTIME=0
    -sINCOMING_MODULE_JS_API=canvas,print,printErr,locateFile
    -sEXPORTED_RUNTIME_METHODS=ccall,FS --no-entry
    "SHELL:-Wl,--undefined=raysynapse_sky" "SHELL:-Wl,--undefined=raysynapse_weather" "SHELL:-Wl,--undefined=raysynapse_upscaling")
add_custom_command(TARGET engine-web-profiles POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${ENGINE_WEB_PROFILE_SOURCE}/index.html" "${ENGINE_WEB_PROFILE_FOLDER}/index.html"
    VERBATIM)
set_property(TARGET engine-web-profiles APPEND PROPERTY LINK_DEPENDS "${ENGINE_WEB_PROFILE_SOURCE}/index.html")

function(_engine_web_profile name source)
    set(target engine-vulkan-${name})
    string(MAKE_C_IDENTIFIER "engine_profile_${name}" entry)
    add_library(${target} STATIC EXCLUDE_FROM_ALL ${source})
    set_property(TARGET ${target} PROPERTY CXX_SCAN_FOR_MODULES OFF)
    target_link_libraries(${target} PRIVATE engine::device)
    target_compile_definitions(${target} PRIVATE main=${entry} ENGINE_WEB_PROFILES=1)
    target_sources(engine-web-profiles PRIVATE $<TARGET_OBJECTS:${target}>)
    set_property(GLOBAL APPEND PROPERTY ENGINE_WEB_PROFILE_NAMES "${name}")
    set_property(GLOBAL APPEND PROPERTY ENGINE_WEB_PROFILE_ENTRIES "${entry}")
    # Everything that the stage calls ask this target to link after, in copy order. The archive itself is never made.
    set(folder "${ENGINE_WEB_PROFILE_FOLDER}/${name}")
    set(inputs "$<TARGET_PROPERTY:${target},LINK_DEPENDS>")
    file(GENERATE OUTPUT "${folder}/inputs.txt" CONTENT "$<JOIN:${inputs},\n>\n")
    add_custom_command(OUTPUT "${folder}/shaders.json"
        COMMAND "${ENGINE_NODE}" "${ENGINE_WEB_PROFILE_SOURCE}/pack.mjs" "${folder}/inputs.txt" "${folder}"
        DEPENDS "${inputs}" "${folder}/inputs.txt" "${ENGINE_WEB_PROFILE_SOURCE}/pack.mjs" VERBATIM)
    add_custom_target(engine-web-profile-${name} DEPENDS "${folder}/shaders.json")
    add_dependencies(engine-web-profiles engine-web-profile-${name})
endfunction()

# The table that profiles.cpp searches.
function(_engine_web_profile_list)
    get_property(names GLOBAL PROPERTY ENGINE_WEB_PROFILE_NAMES)
    get_property(entries GLOBAL PROPERTY ENGINE_WEB_PROFILE_ENTRIES)
    set(text "struct Profile {\n    const char* name;\n    int (*entry)(int, char**);\n};\n")
    set(rows "")
    foreach(name entry IN ZIP_LISTS names entries)
        string(APPEND text "int ${entry}(int, char**);\n")
        string(APPEND rows "    {\"${name}\", ${entry}},\n")
    endforeach()
    string(APPEND text "extern const Profile engineWebProfiles[] = {\n${rows}    {nullptr, nullptr},\n};\n")
    file(GENERATE OUTPUT "${ENGINE_WEB_PROFILE_FOLDER}/table.cpp" CONTENT "${text}")
    target_sources(engine-web-profiles PRIVATE "${ENGINE_WEB_PROFILE_FOLDER}/table.cpp")
endfunction()
cmake_language(DEFER CALL _engine_web_profile_list)
