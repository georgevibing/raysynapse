# HarfBuzz (Old MIT licence) for shaping and SheenBidi (Apache 2.0) for the bidirectional algorithm, at fixed releases
# with verified hashes. They are private to this module and appear in no public header. See NOTICES.md.
#
# For builds without network access and for package managers: -DFETCHCONTENT_SOURCE_DIR_HARFBUZZ=<its sources> and
# -DFETCHCONTENT_SOURCE_DIR_SHEENBIDI=<its sources>.
include(FetchContent)
enable_language(C)
FetchContent_Declare(harfbuzz
    URL https://github.com/harfbuzz/harfbuzz/releases/download/15.2.0/harfbuzz-15.2.0.tar.xz
    URL_HASH SHA256=e2ec49090744383cdbe7df808c1cedaafba06a97be8dc4211fe546ba585f12cb
    SOURCE_SUBDIR src/none # Skips its own build files. One source file is compiled below.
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

add_library(raysynapse-harfbuzz OBJECT EXCLUDE_FROM_ALL "${harfbuzz_SOURCE_DIR}/src/harfbuzz.cc" "${sheenbidi_SOURCE_DIR}/Source/SheenBidi.c")
target_compile_features(raysynapse-harfbuzz PUBLIC cxx_std_20)
target_include_directories(raysynapse-harfbuzz SYSTEM PUBLIC "${harfbuzz_SOURCE_DIR}/src" "${sheenbidi_SOURCE_DIR}/Headers"
    PRIVATE "${sheenbidi_SOURCE_DIR}/Source")
# Only shaping is built, also for fonts that predate OpenType. Optimized for size, because the text module caches shaped
# paragraphs.
target_compile_definitions(raysynapse-harfbuzz PRIVATE SB_CONFIG_UNITY HB_LEAN HB_NO_AAT HB_NO_BEYOND_64K HB_NO_SVG
    HB_OPTIMIZE_SIZE HB_OPTIMIZE_SIZE_MORE HB_MINIMIZE_MEMORY_USAGE HB_NO_UCD_UNASSIGNED)
if(MSVC)
    target_compile_options(raysynapse-harfbuzz PRIVATE /w /Gy /bigobj /utf-8)
else()
    target_compile_options(raysynapse-harfbuzz PRIVATE -w -ffunction-sections -fdata-sections
        $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions> $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>)
    if(EMSCRIPTEN)
        target_compile_options(raysynapse-harfbuzz PRIVATE $<$<NOT:$<CONFIG:Debug>>:-Oz>)
    endif()
endif()
set(harfbuzz_SOURCE_DIR "${harfbuzz_SOURCE_DIR}" PARENT_SCOPE) # Used by cmake/install.cmake for the licences.
set(sheenbidi_SOURCE_DIR "${sheenbidi_SOURCE_DIR}" PARENT_SCOPE)
