# Sound for games: a mixer in C++ and its outputs for Windows and the browser. See docs/sound.md.
set(warnings -Wall -Wextra -Wpedantic -Werror)
if(MSVC)
    set(warnings /W4 /WX /utf-8)
endif()

# Without fused multiply-add every platform rounds the same way and the mixes match.
set(rounding $<IF:$<CXX_COMPILER_ID:MSVC>,/fp:precise,-ffp-contract=off>)

set(output device.cpp output-none.cpp)
if(WIN32)
    set(output device.cpp output-windows.cpp)
elseif(EMSCRIPTEN)
    set(output output-web.cpp)
endif()
add_library(engine-sound STATIC sound.cpp core.cpp echo.cpp decode.cpp codecs.cpp mouth.cpp speak.cpp local.cpp ${output})
add_library(engine::sound ALIAS engine-sound)
target_link_libraries(engine-sound PUBLIC engine::render)
target_compile_options(engine-sound PRIVATE ${warnings} ${rounding})
if(WIN32)
    target_link_libraries(engine-sound PUBLIC ole32)
elseif(EMSCRIPTEN)
    # The mixer and the decoders as a separate WebAssembly module for the audio thread of the browser. It is embedded in
    # the library, so a page serves no other file. Games link the native copy only for offline().
    add_executable(engine-sound-module web/module.cpp core.cpp echo.cpp decode.cpp codecs.cpp)
    # The speech model is separate, because only games with speech carry it (speak.cpp).
    add_executable(engine-mouth-module web/mouth.cpp mouth.cpp)
    # The path is known at configure time, so a change of the module rebuilds output-web.cpp in the same run.
    set(module "${CMAKE_CURRENT_BINARY_DIR}/engine-sound-module.wasm")
    set(mouth "${CMAKE_CURRENT_BINARY_DIR}/engine-mouth-module.wasm")
    set(memory 1024) # Most memory of each module, in MB. output-web.cpp derives the limits of a page from it.
    foreach(part engine-sound-module engine-mouth-module)
        set_target_properties(${part} PROPERTIES SUFFIX ".wasm" RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_CURRENT_BINARY_DIR}>")
        target_compile_features(${part} PRIVATE cxx_std_23)
        target_compile_definitions(${part} PRIVATE NDEBUG)
        target_compile_options(${part} PRIVATE ${warnings} ${rounding} -O3 -msimd128 -fno-exceptions -fno-rtti)
        target_link_options(${part} PRIVATE -O3 --no-entry -sSTANDALONE_WASM -sALLOW_MEMORY_GROWTH=1
            -sINITIAL_MEMORY=2MB -sMAXIMUM_MEMORY=${memory}MB -sSTACK_SIZE=512KB)
        add_dependencies(engine-sound ${part})
    endforeach()
    set_source_files_properties(output-web.cpp PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/web/sound.js;${module}"
        COMPILE_DEFINITIONS "ENGINE_SOUND_SCRIPT=\"${CMAKE_CURRENT_SOURCE_DIR}/web/sound.js\";ENGINE_SOUND_MODULE=\"${module}\";ENGINE_SOUND_MEMORY=${memory}")
    set_source_files_properties(speak.cpp PROPERTIES OBJECT_DEPENDS "${mouth}" COMPILE_DEFINITIONS "ENGINE_SOUND_MOUTH=\"${mouth}\"")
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
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU") # These tests replace new and delete, which GCC reports as a mismatched pair.
        target_compile_options(engine-sound-tests PRIVATE -Wno-mismatched-new-delete)
    endif()
    add_test(NAME engine-sound-tests COMMAND engine-sound-tests)
    add_executable(engine-mouth-tests mouth-tests.cpp)
    target_link_libraries(engine-mouth-tests PRIVATE engine::sound)
    target_compile_options(engine-mouth-tests PRIVATE ${warnings} ${rounding})
    if(EMSCRIPTEN)
        target_link_options(engine-mouth-tests PRIVATE -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1)
    endif()
    add_test(NAME engine-mouth-tests COMMAND engine-mouth-tests)
endif()
