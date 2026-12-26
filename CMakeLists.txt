cmake_minimum_required(VERSION 3.28)
project(RaySynapse LANGUAGES CXX)
if(PROJECT_IS_TOP_LEVEL)
    include(CTest)
endif()
add_subdirectory(engine)
if(RAYSYNAPSE_INSTALL)
    include(GNUInstallDirs)
    install(FILES LICENSE NOTICES.md DESTINATION "${CMAKE_INSTALL_DATADIR}/raysynapse")
endif()

if(PROJECT_IS_TOP_LEVEL AND BUILD_TESTING AND TARGET engine-assets AND TARGET engine-animation)
    add_executable(golden-assets-tests tests/golden-tests.cpp)
    target_link_libraries(golden-assets-tests PRIVATE engine::assets engine::animation engine::stage)
    if(TARGET engine-material-io)
        target_link_libraries(golden-assets-tests PRIVATE engine::material-io)
        target_compile_definitions(golden-assets-tests PRIVATE GOLDEN_MATERIAL_IO)
    endif()
    if(MSVC)
        target_compile_options(golden-assets-tests PRIVATE /W4 /WX /utf-8 /permissive-)
    else()
        target_compile_options(golden-assets-tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    if(EMSCRIPTEN)
        target_link_options(golden-assets-tests PRIVATE -sENVIRONMENT=node -sNODERAWFS=1 -sALLOW_MEMORY_GROWTH=1)
        set_target_properties(golden-assets-tests PROPERTIES SUFFIX ".cjs")
    endif()
    add_test(NAME golden-assets-tests COMMAND golden-assets-tests "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/golden")
    if(TARGET engine-material-io)
        add_test(NAME golden-material-io-tests
            COMMAND golden-assets-tests --material-io-only "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/golden")
    elseif(ENGINE_MATERIAL_JSON)
        add_test(NAME golden-material-io-tests
            COMMAND "${CMAKE_COMMAND}" -E echo "SKIP: golden-material-io-tests skipped (material library and snapshot v1/v2 goldens require nlohmann_json 3.12.0)")
        set_tests_properties(golden-material-io-tests PROPERTIES SKIP_REGULAR_EXPRESSION "SKIP:")
    endif()
    find_program(RAYSYNAPSE_NODE node NO_CMAKE_FIND_ROOT_PATH)
    if(RAYSYNAPSE_NODE)
        add_test(
            NAME tool-revision-tests
            COMMAND "${RAYSYNAPSE_NODE}" --test "${CMAKE_CURRENT_SOURCE_DIR}/tools/tool-revision.test.mjs"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(
            NAME golden-v2-tests
            COMMAND "${RAYSYNAPSE_NODE}" --test "${CMAKE_CURRENT_SOURCE_DIR}/tools/golden-v2.test.mjs"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/node_modules/@gltf-transform/core/package.json")
            add_test(
                NAME import-matrix-tests
                COMMAND "${RAYSYNAPSE_NODE}" --test "${CMAKE_CURRENT_SOURCE_DIR}/tools/import-matrix.test.mjs"
                WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
            if(TARGET engine-level-tests)
                # A glTF level through the importer and the C++ reader, without a GPU.
                add_test(
                    NAME level-import-tests
                    COMMAND "${CMAKE_COMMAND}" -E env "RAYSYNAPSE_LEVEL_DUMP=$<TARGET_FILE:engine-level-tests>"
                            "${RAYSYNAPSE_NODE}" --test "${CMAKE_CURRENT_SOURCE_DIR}/engine/animation/level-tests.mjs"
                    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
            endif()
            if(TARGET engine-body-tests)
                # Models that follow joints, with simpler versions and clusters.
                add_test(
                    NAME body-import-tests
                    COMMAND "${CMAKE_COMMAND}" -E env "RAYSYNAPSE_BODY_TESTS=$<TARGET_FILE:engine-body-tests>"
                            "${RAYSYNAPSE_NODE}" --test "${CMAKE_CURRENT_SOURCE_DIR}/engine/animation/body-tests.mjs"
                    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
            endif()
        endif()
    endif()
endif()

if(PROJECT_IS_TOP_LEVEL AND BUILD_TESTING AND WIN32 AND ENGINE_BUILD_DEVICE)
    add_subdirectory(tools/light-shape)
endif()

# The skies and weathers that a new game can start with.
if(PROJECT_IS_TOP_LEVEL AND BUILD_TESTING)
    add_executable(starter-skies-tests tests/skies.cpp)
    target_link_libraries(starter-skies-tests PRIVATE engine::render)
    if(MSVC)
        target_compile_options(starter-skies-tests PRIVATE /W4 /WX /utf-8 /permissive-)
    else()
        target_compile_options(starter-skies-tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()
    if(EMSCRIPTEN)
        target_link_options(starter-skies-tests PRIVATE -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1)
        set_target_properties(starter-skies-tests PROPERTIES SUFFIX ".cjs")
    endif()
    add_test(NAME starter-skies-tests COMMAND starter-skies-tests)
endif()

# What a new game writes on the player's computer.
if(PROJECT_IS_TOP_LEVEL AND BUILD_TESTING AND WIN32 AND TARGET engine-save AND TARGET engine-input)
    add_executable(starter-keep-tests tests/keep.cpp)
    target_compile_features(starter-keep-tests PRIVATE cxx_std_23)
    target_compile_definitions(starter-keep-tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    target_link_libraries(starter-keep-tests PRIVATE engine::save engine::input user32 gdi32)
    add_test(NAME starter-keep-tests COMMAND starter-keep-tests)
endif()
