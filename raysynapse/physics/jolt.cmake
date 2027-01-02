# Jolt Physics (MIT), pinned to a release and verified by its hash. Used by this module only: no public header includes
# it and no other target inherits its settings. See NOTICES.md.
#
# For builds without a network or with a package manager, set -DFETCHCONTENT_SOURCE_DIR_JOLT=<source directory>.
include(FetchContent)
FetchContent_Declare(jolt
    URL https://codeload.github.com/jrouwe/JoltPhysics/tar.gz/refs/tags/v5.7.0
    URL_HASH SHA256=9a0a405f2375dc4bd9f72486c56e1cbc7794c6a62e42fc48fadea45dfc93dacc
    SOURCE_SUBDIR Jolt/none # Skips Jolt's own build. The sources are selected below.
    SYSTEM)
FetchContent_MakeAvailable(jolt)

file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${jolt_SOURCE_DIR}/Jolt/*.cpp")
# Excludes the text serialization, the hair simulation and the GPU compute code.
list(FILTER sources EXCLUDE REGEX "/Jolt/(ObjectStream|Compute|Shaders|Physics/Hair)/")
list(APPEND sources "${jolt_SOURCE_DIR}/Jolt/ObjectStream/SerializableObject.cpp") # Base class of the settings.
if(NOT EXISTS "${jolt_SOURCE_DIR}/Jolt/Jolt.h")
    message(FATAL_ERROR "No sources of Jolt Physics in ${jolt_SOURCE_DIR}/Jolt")
endif()
add_library(raysynapse-jolt OBJECT EXCLUDE_FROM_ALL ${sources})
target_compile_features(raysynapse-jolt PUBLIC cxx_std_17)
target_include_directories(raysynapse-jolt SYSTEM PUBLIC "${jolt_SOURCE_DIR}")
target_precompile_headers(raysynapse-jolt PRIVATE "${jolt_SOURCE_DIR}/Jolt/Jolt.h")
# Cross-platform deterministic results, independent of the compiler and the number of threads.
target_compile_definitions(raysynapse-jolt PUBLIC JPH_CROSS_PLATFORM_DETERMINISTIC JPH_OBJECT_LAYER_BITS=16
    JPH_DISABLE_CUSTOM_ALLOCATOR $<$<CONFIG:Debug>:JPH_ENABLE_ASSERTS>)
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" processor)
if(MSVC)
    target_compile_options(raysynapse-jolt PUBLIC /fp:precise PRIVATE /Gy /GR- /w)
    if(NOT processor MATCHES "arm")
        target_compile_definitions(raysynapse-jolt PUBLIC JPH_USE_SSE4_1 JPH_USE_SSE4_2)
    endif()
else()
    # Disables contraction to fused multiply-add, which would make results depend on the processor. Do not set
    # -ffp-model: it enables contraction again.
    target_compile_options(raysynapse-jolt PUBLIC -ffp-contract=off PRIVATE -fno-exceptions -fno-rtti -w)
    if(EMSCRIPTEN)
        target_compile_options(raysynapse-jolt PUBLIC -msimd128 -msse4.2)
    elseif(processor MATCHES "x86_64|amd64" AND NOT CMAKE_OSX_ARCHITECTURES MATCHES "arm64")
        target_compile_options(raysynapse-jolt PUBLIC -msse4.2 -mpopcnt -mfpmath=sse)
    endif()
endif()
set(jolt_SOURCE_DIR "${jolt_SOURCE_DIR}" PARENT_SCOPE) # Used by cmake/install.cmake for the licence.
