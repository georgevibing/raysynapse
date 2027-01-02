cmake_minimum_required(VERSION 3.28)
project(ModelViewer LANGUAGES CXX)

include(CTest)

set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RaySynapse checkout")
set(raysynapse_root "${RAYSYNAPSE_ROOT}/raysynapse")
set(RAYSYNAPSE_BUILD_ASSETS ON)
set(RAYSYNAPSE_BUILD_DEVICE ON)
set(RAYSYNAPSE_BUILD_ANIMATION ON)
set(_mv_basis_cache "${RAYSYNAPSE_BASIS_CACHE_DIR}")
if(NOT _mv_basis_cache AND DEFINED ENV{RAYSYNAPSE_BASIS_DIR} AND NOT "$ENV{RAYSYNAPSE_BASIS_DIR}" STREQUAL "")
    set(_mv_basis_cache "$ENV{RAYSYNAPSE_BASIS_DIR}")
endif()
if(NOT _mv_basis_cache AND EXISTS "${RAYSYNAPSE_ROOT}/out/tools/basis-1.50.0.2/transcoder/basisu_transcoder.cpp")
    set(_mv_basis_cache "${RAYSYNAPSE_ROOT}/out/tools/basis-1.50.0.2")
endif()
if(_mv_basis_cache AND EXISTS "${_mv_basis_cache}/transcoder/basisu_transcoder.cpp")
    set(_mv_want_transcoder ON)
else()
    set(_mv_want_transcoder OFF)
endif()
if(NOT DEFINED RAYSYNAPSE_BASIS_TRANSCODER)
    set(_MV_TRANSCODER_AUTO ON CACHE INTERNAL "")
    set(RAYSYNAPSE_BASIS_TRANSCODER ${_mv_want_transcoder} CACHE BOOL "Enable optional pinned Basis Universal transcoder for runtime UASTC textures" FORCE)
elseif(_MV_TRANSCODER_AUTO AND NOT _mv_basis_cache STREQUAL "${_MV_LAST_BASIS_CACHE}")
    set(RAYSYNAPSE_BASIS_TRANSCODER ${_mv_want_transcoder} CACHE BOOL "Enable optional pinned Basis Universal transcoder for runtime UASTC textures" FORCE)
elseif(NOT DEFINED _MV_TRANSCODER_AUTO)
    set(_MV_TRANSCODER_AUTO OFF CACHE INTERNAL "")
endif()
set(_MV_LAST_BASIS_CACHE "${_mv_basis_cache}" CACHE INTERNAL "")
set(_model_viewer_build_testing "${BUILD_TESTING}")
set(BUILD_TESTING OFF)
add_subdirectory("${raysynapse_root}" renderer)
set(BUILD_TESTING "${_model_viewer_build_testing}")
unset(_model_viewer_build_testing)

find_program(MODEL_VIEWER_NODE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)

set(player_dir "${CMAKE_CURRENT_BINARY_DIR}/player")
set(example_pack "${CMAKE_CURRENT_BINARY_DIR}/example.pack")

add_custom_command(
    OUTPUT "${example_pack}"
    COMMAND "${CMAKE_COMMAND}" -E env "RAYSYNAPSE_ROOT=${RAYSYNAPSE_ROOT}"
        "${MODEL_VIEWER_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/model.mjs" "${example_pack}"
    DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/model.mjs"
        "${raysynapse_root}/assets/pack.mjs"
    COMMENT "Generating model-viewer example.pack"
    VERBATIM)
add_custom_target(model-viewer-example-pack DEPENDS "${example_pack}")

add_executable(model-viewer main.cpp)
set_target_properties(model-viewer PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${player_dir}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${player_dir}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${player_dir}"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${player_dir}"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${player_dir}")
target_link_libraries(model-viewer PRIVATE RaySynapse::device RaySynapse::assets RaySynapse::animation)
add_dependencies(model-viewer model-viewer-example-pack)
set_property(TARGET model-viewer APPEND PROPERTY LINK_DEPENDS "${example_pack}")
raysynapse_stage_pipeline(model-viewer)
raysynapse_stage_output(model-viewer)
raysynapse_stage_photometric(model-viewer)
raysynapse_stage_lobes(model-viewer) # Glass, cloth and brushed metal in a dropped glTF.
raysynapse_stage_upscaling(model-viewer) # After the camera variants used by every profile.

if(EMSCRIPTEN)
    set_target_properties(model-viewer PROPERTIES
        OUTPUT_NAME "viewer"
        SUFFIX ".js"
        CXX_SCAN_FOR_MODULES OFF)
    target_compile_options(model-viewer PRIVATE -Wall -Wextra)
    target_link_options(model-viewer PRIVATE
        -sMODULARIZE=1
        -sEXPORT_ES6=1
        -sEXPORT_NAME=createViewer
        -sALLOW_MEMORY_GROWTH=1
        -sSTACK_SIZE=1048576
        -sENVIRONMENT=web
        -sEXPORTED_RUNTIME_METHODS=FS,UTF8ToString
        -sNO_EXIT_RUNTIME=1
        --no-entry
        "SHELL:--preload-file \"${example_pack}@/example.pack\"")

    set(web_dir "${CMAKE_CURRENT_SOURCE_DIR}/web")
    file(GLOB_RECURSE web_sources CONFIGURE_DEPENDS "${web_dir}/*")
    set(staged_web)
    foreach(src IN LISTS web_sources)
        if(IS_DIRECTORY "${src}")
            continue()
        endif()
        file(RELATIVE_PATH rel "${web_dir}" "${src}")
        set(dst "${player_dir}/${rel}")
        get_filename_component(dst_dir "${dst}" DIRECTORY)
        add_custom_command(
            OUTPUT "${dst}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${dst_dir}"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${src}" "${dst}"
            DEPENDS "${src}"
            VERBATIM)
        list(APPEND staged_web "${dst}")
    endforeach()
    # What a game import will do with a dropped file, in the importer's own words.
    add_custom_command(
        OUTPUT "${player_dir}/model-report.mjs"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${raysynapse_root}/animation/model-report.mjs" "${player_dir}/model-report.mjs"
        DEPENDS "${raysynapse_root}/animation/model-report.mjs"
        VERBATIM)
    list(APPEND staged_web "${player_dir}/model-report.mjs")
    # Stage the pinned Basis Universal Wasm transcoder from the unified cache when present (no network fetch).
    set(_mv_wasm_dir "${_mv_basis_cache}")
    if(NOT _mv_wasm_dir AND EXISTS "${RAYSYNAPSE_ROOT}/out/tools/basis-1.50.0.2/basis_transcoder.wasm")
        set(_mv_wasm_dir "${RAYSYNAPSE_ROOT}/out/tools/basis-1.50.0.2")
    endif()
    if(_mv_wasm_dir AND EXISTS "${_mv_wasm_dir}/basis_transcoder.js" AND EXISTS "${_mv_wasm_dir}/basis_transcoder.wasm")
        foreach(_basis_wasm basis_transcoder.js basis_transcoder.wasm)
            add_custom_command(
                OUTPUT "${player_dir}/${_basis_wasm}"
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_mv_wasm_dir}/${_basis_wasm}" "${player_dir}/${_basis_wasm}"
                DEPENDS "${_mv_wasm_dir}/${_basis_wasm}"
                COMMENT "Staging cached ${_basis_wasm} for browser viewer"
                VERBATIM)
            list(APPEND staged_web "${player_dir}/${_basis_wasm}")
        endforeach()
    endif()
    if(staged_web)
        add_custom_target(model-viewer-web-assets DEPENDS ${staged_web})
        add_dependencies(model-viewer model-viewer-web-assets)
    endif()
elseif(WIN32)
    target_compile_definitions(model-viewer PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    target_link_libraries(model-viewer PRIVATE user32)
    if(MSVC)
        target_compile_options(model-viewer PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /EHsc)
    else()
        target_compile_options(model-viewer PRIVATE -Wall -Wextra)
    endif()
    add_custom_command(TARGET model-viewer POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${example_pack}" "$<TARGET_FILE_DIR:model-viewer>/example.pack"
        VERBATIM)
endif()

if(BUILD_TESTING)
    set(test_dir "${CMAKE_CURRENT_BINARY_DIR}/tests")
    add_executable(model-viewer-tests main.cpp)
    set_target_properties(model-viewer-tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${test_dir}"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${test_dir}"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${test_dir}"
        RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${test_dir}"
        RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${test_dir}")
    target_compile_definitions(model-viewer-tests PRIVATE MODEL_VIEWER_RUN_TESTS=1)
    target_link_libraries(model-viewer-tests PRIVATE RaySynapse::assets RaySynapse::render)
    if(EMSCRIPTEN)
        file(MAKE_DIRECTORY "${test_dir}")
        if(NOT EXISTS "${test_dir}/package.json")
            file(WRITE "${test_dir}/package.json" [=[{"type":"commonjs"}]=])
        endif()
        set_property(TARGET model-viewer-tests PROPERTY CXX_SCAN_FOR_MODULES OFF)
        target_compile_options(model-viewer-tests PRIVATE -Wall -Wextra)
        target_link_options(model-viewer-tests PRIVATE -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1)
    elseif(MSVC)
        target_compile_options(model-viewer-tests PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /EHsc)
    else()
        target_compile_options(model-viewer-tests PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME model-viewer-tests COMMAND model-viewer-tests)
    if(WIN32 AND NOT EMSCRIPTEN)
        add_test(NAME viewer-grade-options COMMAND "${MODEL_VIEWER_NODE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/check-grade.mjs" "$<TARGET_FILE:model-viewer>")
        add_test(NAME viewer-tone-options COMMAND model-viewer --tone neutral --studio --bloom 0 --help)
        set_tests_properties(viewer-tone-options PROPERTIES PASS_REGULAR_EXPRESSION "--tone neutral")
        add_test(NAME viewer-tone-invalid COMMAND model-viewer --tone unknown --help)
        set_tests_properties(viewer-tone-invalid PROPERTIES PASS_REGULAR_EXPRESSION "Invalid --tone")
        add_test(NAME viewer-tone-missing COMMAND model-viewer --tone)
        set_tests_properties(viewer-tone-missing PROPERTIES PASS_REGULAR_EXPRESSION "Missing value for --tone")
    endif()
    set(ribbon "${test_dir}/ribbon.rig")
    add_custom_command(
        OUTPUT "${ribbon}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${test_dir}"
        COMMAND "${MODEL_VIEWER_NODE}" "${raysynapse_root}/animation/ribbon.mjs" "${ribbon}"
        DEPENDS "${raysynapse_root}/animation/ribbon.mjs" "${raysynapse_root}/animation/pack.mjs"
                "${raysynapse_root}/assets/pack.mjs"
        VERBATIM)
    add_custom_target(model-viewer-ribbon DEPENDS "${ribbon}")
    # Offline checker, never copied into the viewer's player directory.
    add_executable(lens-sequence lens-sequence.cpp)
    target_link_libraries(lens-sequence PRIVATE RaySynapse::render)
    set_target_properties(lens-sequence PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "$<1:${test_dir}>" CXX_SCAN_FOR_MODULES OFF)
    if(EMSCRIPTEN)
        target_compile_options(lens-sequence PRIVATE -fexceptions)
        target_link_options(lens-sequence PRIVATE -fexceptions -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1)
    elseif(MSVC)
        target_compile_options(lens-sequence PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /EHsc)
    endif()
    add_test(NAME lens-manifest COMMAND "${MODEL_VIEWER_NODE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/check-lens.mjs" "$<TARGET_FILE:lens-sequence>")

    add_executable(pose-oracle pose-oracle.cpp)
    target_link_libraries(pose-oracle PRIVATE RaySynapse::animation)
    add_dependencies(pose-oracle model-viewer-ribbon)
    if(EMSCRIPTEN)
        set_target_properties(pose-oracle PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${test_dir}" CXX_SCAN_FOR_MODULES OFF)
        target_compile_options(pose-oracle PRIVATE -Wall -Wextra)
        target_link_options(pose-oracle PRIVATE -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1 -sNODERAWFS=1)
    elseif(MSVC)
        target_compile_options(pose-oracle PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /EHsc)
    endif()
    add_test(NAME pose-controls COMMAND pose-oracle --self-test)
    add_test(NAME pose-ribbon COMMAND pose-oracle "${ribbon}")
    foreach(suite IN ITEMS optics scene-fx clip lens-reference quality-plan shot-track import-camera upscaling)
        add_executable(${suite}-tests ${suite}-tests.cpp)
        target_link_libraries(${suite}-tests PRIVATE RaySynapse::render)
        if(EMSCRIPTEN)
            set_target_properties(${suite}-tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${test_dir}" CXX_SCAN_FOR_MODULES OFF)
            target_link_options(${suite}-tests PRIVATE -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1)
        elseif(MSVC)
            target_compile_options(${suite}-tests PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /EHsc)
        endif()
        if(suite STREQUAL "clip")
            target_link_libraries(clip-tests PRIVATE RaySynapse::animation)
            add_dependencies(clip-tests model-viewer-ribbon)
            if(EMSCRIPTEN)
                target_link_options(clip-tests PRIVATE -sNODERAWFS=1)
            endif()
            add_test(NAME clip-tests COMMAND clip-tests "${ribbon}")
        else()
            add_test(NAME ${suite}-tests COMMAND ${suite}-tests)
        endif()
    endforeach()
endif()
