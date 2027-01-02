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
add_library(raysynapse-sound STATIC sound.cpp core.cpp echo.cpp decode.cpp codecs.cpp mouth.cpp speak.cpp local.cpp ${output})
add_library(RaySynapse::sound ALIAS raysynapse-sound)
target_link_libraries(raysynapse-sound PUBLIC RaySynapse::render)
target_compile_options(raysynapse-sound PRIVATE ${warnings} ${rounding})
if(WIN32)
    target_link_libraries(raysynapse-sound PUBLIC ole32)
elseif(EMSCRIPTEN)
    # The mixer and the decoders as a separate WebAssembly module for the audio thread of the browser. It is embedded in
    # the library, so a page serves no other file. Games link the native copy only for offline().
    add_executable(raysynapse-sound-module web/module.cpp core.cpp echo.cpp decode.cpp codecs.cpp)
    # The speech model is separate, because only games with speech carry it (speak.cpp).
    add_executable(raysynapse-mouth-module web/mouth.cpp mouth.cpp)
    # The path is known at configure time, so a change of the module rebuilds output-web.cpp in the same run.
    set(module "${CMAKE_CURRENT_BINARY_DIR}/raysynapse-sound-module.wasm")
    set(mouth "${CMAKE_CURRENT_BINARY_DIR}/raysynapse-mouth-module.wasm")
    set(memory 1024) # Most memory of each module, in MB. output-web.cpp derives the limits of a page from it.
    foreach(part raysynapse-sound-module raysynapse-mouth-module)
        set_target_properties(${part} PROPERTIES SUFFIX ".wasm" RUNTIME_OUTPUT_DIRECTORY "$<1:${CMAKE_CURRENT_BINARY_DIR}>")
        target_compile_features(${part} PRIVATE cxx_std_23)
        target_compile_definitions(${part} PRIVATE NDEBUG)
        target_compile_options(${part} PRIVATE ${warnings} ${rounding} -O3 -msimd128 -fno-exceptions -fno-rtti)
        target_link_options(${part} PRIVATE -O3 --no-entry -sSTANDALONE_WASM -sALLOW_MEMORY_GROWTH=1
            -sINITIAL_MEMORY=2MB -sMAXIMUM_MEMORY=${memory}MB -sSTACK_SIZE=512KB)
        add_dependencies(raysynapse-sound ${part})
    endforeach()
    set_source_files_properties(output-web.cpp PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/web/sound.js;${module}"
        COMPILE_DEFINITIONS "RAYSYNAPSE_SOUND_SCRIPT=\"${CMAKE_CURRENT_SOURCE_DIR}/web/sound.js\";RAYSYNAPSE_SOUND_MODULE=\"${module}\";RAYSYNAPSE_SOUND_MEMORY=${memory}")
    set_source_files_properties(speak.cpp PROPERTIES OBJECT_DEPENDS "${mouth}" COMPILE_DEFINITIONS "RAYSYNAPSE_SOUND_MOUTH=\"${mouth}\"")
else()
    find_package(Threads REQUIRED)
    target_link_libraries(raysynapse-sound PUBLIC Threads::Threads)
endif()

if(BUILD_TESTING)
    add_executable(raysynapse-sound-tests tests.cpp)
    target_link_libraries(raysynapse-sound-tests PRIVATE RaySynapse::sound)
    target_compile_options(raysynapse-sound-tests PRIVATE ${warnings} ${rounding})
    if(EMSCRIPTEN)
        target_link_options(raysynapse-sound-tests PRIVATE -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1)
        add_executable(raysynapse-sound-page web/test-page.cpp) # For web/page.test.mjs.
        set_target_properties(raysynapse-sound-page PROPERTIES SUFFIX ".html")
        target_link_libraries(raysynapse-sound-page PRIVATE RaySynapse::sound)
        target_compile_options(raysynapse-sound-page PRIVATE ${warnings})
        target_link_options(raysynapse-sound-page PRIVATE -sALLOW_MEMORY_GROWTH=1 -sEXPORTED_RUNTIME_METHODS=ccall)
    endif()
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU") # These tests replace new and delete, which GCC reports as a mismatched pair.
        target_compile_options(raysynapse-sound-tests PRIVATE -Wno-mismatched-new-delete)
    endif()
    add_test(NAME raysynapse-sound-tests COMMAND raysynapse-sound-tests)
    add_executable(raysynapse-mouth-tests mouth-tests.cpp)
    target_link_libraries(raysynapse-mouth-tests PRIVATE RaySynapse::sound)
    target_compile_options(raysynapse-mouth-tests PRIVATE ${warnings} ${rounding})
    if(EMSCRIPTEN)
        target_link_options(raysynapse-mouth-tests PRIVATE -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1)
    endif()
    add_test(NAME raysynapse-mouth-tests COMMAND raysynapse-mouth-tests)
endif()
