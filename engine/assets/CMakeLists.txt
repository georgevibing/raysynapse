add_library(engine-assets STATIC pack.cpp)
add_library(engine::assets ALIAS engine-assets)
target_link_libraries(engine-assets PUBLIC engine::render)
if(MSVC)
    target_compile_options(engine-assets PRIVATE /W4 /WX)
else()
    target_compile_options(engine-assets PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

if(BUILD_TESTING OR ENGINE_BUILD_SAMPLE)
    find_program(ENGINE_NODE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
    set(STUDIO "${CMAKE_CURRENT_BINARY_DIR}/studio.pack")
    add_custom_command(
        OUTPUT "${STUDIO}"
        COMMAND "${ENGINE_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/studio.mjs" "${STUDIO}"
        DEPENDS studio.mjs pack.mjs
        COMMENT "Packing the independent renderer test fixture"
        VERBATIM)
    add_custom_target(engine-studio-pack DEPENDS "${STUDIO}")
    set_property(TARGET engine-studio-pack PROPERTY PACK_PATH "${STUDIO}")
endif()

if(BUILD_TESTING)
    add_executable(engine-assets-tests tests.cpp)
    target_link_libraries(engine-assets-tests PRIVATE engine::assets)
    add_dependencies(engine-assets-tests engine-studio-pack)
    if(EMSCRIPTEN)
        target_link_options(engine-assets-tests PRIVATE -sENVIRONMENT=node -sNODERAWFS=1 -sALLOW_MEMORY_GROWTH=1)
    endif()
    add_test(NAME engine-assets-tests COMMAND engine-assets-tests "${STUDIO}")
    option(ENGINE_TEST_GLTF "Test the optional Node glTF compiler with installed dependencies" OFF)
    if(ENGINE_TEST_GLTF)
        set(GLTF_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
        add_test(NAME engine-gltf-compile
            COMMAND "${ENGINE_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/gltf-tests.mjs" "${GLTF_DIR}")
        set_tests_properties(engine-gltf-compile PROPERTIES FIXTURES_SETUP compiled-gltf)
        add_test(NAME engine-gltf-read
            COMMAND engine-assets-tests "${GLTF_DIR}/studio.pack" "${GLTF_DIR}/plain.pack")
        set_tests_properties(engine-gltf-read PROPERTIES FIXTURES_REQUIRED compiled-gltf)
        set(surface_dir "${CMAKE_CURRENT_BINARY_DIR}/surfaces")
        add_test(NAME engine-surface-compile
            COMMAND "${ENGINE_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/fidelity-tests.mjs" "${surface_dir}")
        set_tests_properties(engine-surface-compile PROPERTIES FIXTURES_SETUP compiled-surfaces)
        add_test(NAME engine-surface-read COMMAND engine-assets-tests --surfaces "${surface_dir}")
        set_tests_properties(engine-surface-read PROPERTIES FIXTURES_REQUIRED compiled-surfaces)
    endif()
endif()
