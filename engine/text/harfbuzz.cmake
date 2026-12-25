# HarfBuzz (old MIT licence) joins letters and SheenBidi (Apache 2.0) orders them, both at a fixed release that is checked
# by its hash. Only this module sees them: no header of ours names one. See NOTICES.md.
#
# Without a network, or for a package manager, give -DFETCHCONTENT_SOURCE_DIR_HARFBUZZ=<its sources> and
# -DFETCHCONTENT_SOURCE_DIR_SHEENBIDI=<its sources>.
include(FetchContent)
enable_language(C)
FetchContent_Declare(harfbuzz
    URL https://github.com/harfbuzz/harfbuzz/releases/download/15.2.0/harfbuzz-15.2.0.tar.xz
    URL_HASH SHA256=e2ec49090744383cdbe7df808c1cedaafba06a97be8dc4211fe546ba585f12cb
    SOURCE_SUBDIR src/none # Its own build stays out. This one compiles one file.
    SYSTEM)
FetchContent_Declare(sheenbidi
    URL https://codeload.github.com/Tehreer/SheenBidi/tar.gz/refs/tags/v3.1.0
    URL_HASH SHA256=623545ee563622f60e87a8bdb9c4ae708d979416dcaad10d497ac06c5cd5dac1
    SOURCE_SUBDIR Source/none
    SYSTEM)
FetchContent_MakeAvailable(harfbuzz sheenbidi)
foreach(file IN ITEMS "${harfbuzz_SOURCE_DIR}/src/harfbuzz.cc" "${sheenbidi_SOURCE_DIR}/Source/SheenBidi.c")
    if(NOT EXISTS "${file}")
        message(FATAL_ERROR "No sources at ${file}")
    endif()
endforeach()

add_library(engine-harfbuzz OBJECT EXCLUDE_FROM_ALL "${harfbuzz_SOURCE_DIR}/src/harfbuzz.cc" "${sheenbidi_SOURCE_DIR}/Source/SheenBidi.c")
target_compile_features(engine-harfbuzz PUBLIC cxx_std_20)
target_include_directories(engine-harfbuzz SYSTEM PUBLIC "${harfbuzz_SOURCE_DIR}/src" "${sheenbidi_SOURCE_DIR}/Headers"
    PRIVATE "${sheenbidi_SOURCE_DIR}/Source")
# Shaping alone, also with fonts from before OpenType. The text module keeps what it shaped, so small beats fast here.
target_compile_definitions(engine-harfbuzz PRIVATE SB_CONFIG_UNITY HB_LEAN HB_NO_AAT HB_NO_BEYOND_64K HB_NO_SVG
    HB_OPTIMIZE_SIZE HB_OPTIMIZE_SIZE_MORE HB_MINIMIZE_MEMORY_USAGE HB_NO_UCD_UNASSIGNED)
if(MSVC)
    target_compile_options(engine-harfbuzz PRIVATE /w /Gy /bigobj /utf-8)
else()
    target_compile_options(engine-harfbuzz PRIVATE -w -ffunction-sections -fdata-sections
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions> $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>)
    if(EMSCRIPTEN)
        target_compile_options(engine-harfbuzz PRIVATE $<$<NOT:$<CONFIG:Debug>>:-Oz>)
    endif()
endif()
set(harfbuzz_SOURCE_DIR "${harfbuzz_SOURCE_DIR}" PARENT_SCOPE) # For the licences in cmake/install.cmake.
set(sheenbidi_SOURCE_DIR "${sheenbidi_SOURCE_DIR}" PARENT_SCOPE)
