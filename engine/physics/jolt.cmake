# Jolt Physics (MIT), at a fixed release that is checked by its hash. Only this module sees it: no header of ours
# names it and no other target gets its settings. See NOTICES.md.
#
# Without a network, or for a package manager, give -DFETCHCONTENT_SOURCE_DIR_JOLT=<its sources>.
include(FetchContent)
FetchContent_Declare(jolt
    URL https://codeload.github.com/jrouwe/JoltPhysics/tar.gz/refs/tags/v5.7.0
    URL_HASH SHA256=9a0a405f2375dc4bd9f72486c56e1cbc7794c6a62e42fc48fadea45dfc93dacc
    SOURCE_SUBDIR Jolt/none # Its own build stays out. This one picks the sources.
    SYSTEM)
FetchContent_MakeAvailable(jolt)

file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${jolt_SOURCE_DIR}/Jolt/*.cpp")
# Its text format, its simulation of hair and what that computes on a GPU.
list(FILTER sources EXCLUDE REGEX "/Jolt/(ObjectStream|Compute|Shaders|Physics/Hair)/")
list(APPEND sources "${jolt_SOURCE_DIR}/Jolt/ObjectStream/SerializableObject.cpp") # The base of its settings.
if(NOT EXISTS "${jolt_SOURCE_DIR}/Jolt/Jolt.h")
    message(FATAL_ERROR "No sources of Jolt Physics in ${jolt_SOURCE_DIR}/Jolt")
endif()
add_library(engine-jolt OBJECT EXCLUDE_FROM_ALL ${sources})
target_compile_features(engine-jolt PUBLIC cxx_std_17)
target_include_directories(engine-jolt SYSTEM PUBLIC "${jolt_SOURCE_DIR}")
target_precompile_headers(engine-jolt PRIVATE "${jolt_SOURCE_DIR}/Jolt/Jolt.h")
# The same input gives the same result on every platform, compiler and number of threads.
target_compile_definitions(engine-jolt PUBLIC JPH_CROSS_PLATFORM_DETERMINISTIC JPH_OBJECT_LAYER_BITS=16
    JPH_DISABLE_CUSTOM_ALLOCATOR $<$<CONFIG:Debug>:JPH_ENABLE_ASSERTS>)
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" processor)
if(MSVC)
    target_compile_options(engine-jolt PUBLIC /fp:precise PRIVATE /Gy /GR- /w)
    if(NOT processor MATCHES "arm")
        target_compile_definitions(engine-jolt PUBLIC JPH_USE_SSE4_1 JPH_USE_SSE4_2)
    endif()
else()
    # One rounding for a product and a sum together would give every processor its own result. Leave -ffp-model out: it
    # turns that on again.
    target_compile_options(engine-jolt PUBLIC -ffp-contract=off PRIVATE -fno-exceptions -fno-rtti -w)
    if(EMSCRIPTEN)
        target_compile_options(engine-jolt PUBLIC -msimd128 -msse4.2)
    elseif(processor MATCHES "x86_64|amd64" AND NOT CMAKE_OSX_ARCHITECTURES MATCHES "arm64")
        target_compile_options(engine-jolt PUBLIC -msse4.2 -mpopcnt -mfpmath=sse)
    endif()
endif()
set(jolt_SOURCE_DIR "${jolt_SOURCE_DIR}" PARENT_SCOPE) # For its licence in cmake/install.cmake.
