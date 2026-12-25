# Sound for games: a mixer in C++ and its outputs for Windows and the browser. See docs/sound.md.
set(warnings -Wall -Wextra -Wpedantic -Werror)
if(MSVC)
    set(warnings /W4 /WX /utf-8)
endif()

# Multiplies and adds are not fused, so every platform rounds the same way and the mixes match.
set(rounding $<IF:$<CXX_COMPILER_ID:MSVC>,/fp:precise,-ffp-contract=off>)

set(output device.cpp output-none.cpp)
if(WIN32)
    set(output device.cpp output-windows.cpp)
elseif(EMSCRIPTEN)
    set(output output-web.cpp)
endif()
add_library(engine-sound STATIC sound.cpp core.cpp echo.cpp decode.cpp codecs.cpp local.cpp ${output})
add_library(engine::sound ALIAS engine-sound)
target_link_libraries(engine-sound PUBLIC engine::render)
target_compile_options(engine-sound PRIVATE ${warnings} ${rounding})
if(WIN32)
    target_link_libraries(engine-sound PUBLIC ole32) # Part of Windows.
elseif(EMSCRIPTEN)
    # The mixer and the decoders again, as a module of their own for the audio thread of the browser. It is
    # built into the library, so a page has no other file to serve. Games link neither copy twice: the first
    # one is only there for offline().
    add_executable(engine-sound-module web/module.cpp core.cpp echo.cpp decode.cpp codecs.cpp)
    # A path that is known now, so that a change of the module builds output-web.cpp again in the same run.
    set(module "${CMAKE_CURRENT_BINARY_DIR}/engine-sound-module.wasm")
    set_target_properties(engine-sound-module PROPERTIES SUFFIX ".wasm" RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_CURRENT_BINARY_DIR}>")
    target_compile_features(engine-sound-module PRIVATE cxx_std_23)
    target_compile_definitions(engine-sound-module PRIVATE NDEBUG)
    target_compile_options(engine-sound-module PRIVATE ${warnings} ${rounding} -O3 -msimd128 -fno-exceptions -fno-rtti)
    target_link_options(engine-sound-module PRIVATE -O3 --no-entry -sSTANDALONE_WASM -sALLOW_MEMORY_GROWTH=1
        -sINITIAL_MEMORY=2MB -sMAXIMUM_MEMORY=1GB -sSTACK_SIZE=512KB)
    add_dependencies(engine-sound engine-sound-module)
    set_source_files_properties(output-web.cpp PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/web/sound.js;${module}"
        COMPILE_DEFINITIONS "ENGINE_SOUND_SCRIPT=\"${CMAKE_CURRENT_SOURCE_DIR}/web/sound.js\";ENGINE_SOUND_MODULE=\"${module}\"")
else()
    find_package(Threads REQUIRED)
    target_link_libraries(engine-sound PUBLIC Threads::Threads)
endif()

if(BUILD_TESTING)
    add_executable(engine-sound-tests tests.cpp)
    target_link_libraries(engine-sound-tests PRIVATE engine::sound)
    target_compile_options(engine-sound-tests PRIVATE ${warnings} ${rounding})
    if(EMSCRIPTEN)
        target_link_options(engine-sound-tests PRIVATE -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1)
        add_executable(engine-sound-page web/test-page.cpp) # For web/page.test.mjs.
        set_target_properties(engine-sound-page PROPERTIES SUFFIX ".html")
        target_link_libraries(engine-sound-page PRIVATE engine::sound)
        target_compile_options(engine-sound-page PRIVATE ${warnings})
        target_link_options(engine-sound-page PRIVATE -sALLOW_MEMORY_GROWTH=1 -sEXPORTED_RUNTIME_METHODS=ccall)
    endif()
    add_test(NAME engine-sound-tests COMMAND engine-sound-tests)
endif()
