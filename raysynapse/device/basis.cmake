# SPDX-License-Identifier: MIT
# Optional pinned Basis Universal v1_50_0_2 C++ transcoder for runtime UASTC
# transcoding to BC7, ASTC 4x4, ETC2 RGBA8 and RGBA8. Off by default.
set(BASIS_VERSION "v1_50_0_2")
set(BASIS_COMMIT "b76a431c6a39c07fe8bb2edf1cbf44781150ed6b")
set(BASIS_ROOT "${CMAKE_CURRENT_BINARY_DIR}/basis-${BASIS_VERSION}")
set(RAYSYNAPSE_BASIS_CACHE_DIR "" CACHE PATH "Optional offline cache directory holding pinned Basis Universal v1_50_0_2 files")
file(MAKE_DIRECTORY "${BASIS_ROOT}/transcoder")

# Resolve unified cache folder shared with raysynapse/assets/basis.mjs (Wasm + C++ sources).
set(_basis_cache "${RAYSYNAPSE_BASIS_CACHE_DIR}")
if(NOT _basis_cache AND DEFINED ENV{RAYSYNAPSE_BASIS_DIR} AND NOT "$ENV{RAYSYNAPSE_BASIS_DIR}" STREQUAL "")
    set(_basis_cache "$ENV{RAYSYNAPSE_BASIS_DIR}")
endif()
if(NOT _basis_cache AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../../out/tools/basis-1.50.0.2/transcoder/basisu_transcoder.cpp")
    set(_basis_cache "${CMAKE_CURRENT_LIST_DIR}/../../out/tools/basis-1.50.0.2")
endif()

function(basis_file path checksum)
    set(file "${BASIS_ROOT}/${path}")
    if(_basis_cache AND EXISTS "${_basis_cache}/${path}")
        file(SHA256 "${_basis_cache}/${path}" actual)
        if(NOT actual STREQUAL checksum)
            message(FATAL_ERROR "Unexpected SHA-256 for cached Basis Universal ${path}")
        endif()
        configure_file("${_basis_cache}/${path}" "${file}" COPYONLY)
        return()
    endif()
    if(EXISTS "${file}")
        file(SHA256 "${file}" actual)
        if(actual STREQUAL checksum)
            return()
        endif()
    endif()
    if(DEFINED ENV{RAYSYNAPSE_OFFLINE} AND NOT "$ENV{RAYSYNAPSE_OFFLINE}" STREQUAL "" AND NOT "$ENV{RAYSYNAPSE_OFFLINE}" STREQUAL "0")
        message(FATAL_ERROR "Basis Universal ${path} is not in cache and RAYSYNAPSE_OFFLINE is set. Run `node raysynapse/assets/basis.mjs --fetch` while online.")
    endif()
    # Downloads can fail temporarily. The mirror has the same file, and each server is retried after
    # a delay.
    foreach(wait 2 6 20 0)
        foreach(address
                "https://raw.githubusercontent.com/BinomialLLC/basis_universal/${BASIS_COMMIT}"
                "https://cdn.jsdelivr.net/gh/BinomialLLC/basis_universal@${BASIS_COMMIT}")
            file(DOWNLOAD "${address}/${path}" "${file}" STATUS status TLS_VERIFY ON)
            list(GET status 0 code)
            if(code EQUAL 0)
                file(SHA256 "${file}" actual)
                if(actual STREQUAL checksum)
                    return()
                endif()
                set(status "unexpected SHA-256 ${actual}")
            endif()
        endforeach()
        execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep ${wait})
    endforeach()
    file(REMOVE "${file}")
    message(FATAL_ERROR "Cannot download Basis Universal ${path} (${status}). Run `node raysynapse/assets/basis.mjs --fetch` while online.")
endfunction()

basis_file(LICENSE c71d239df91726fc519c6eb72d318ec65820627232b2f796219e87dcf35d0ab4)
basis_file(transcoder/basisu.h 0311f200fa1c425ddf1e6e86caf0046cf28f9802d5ab6034a73ee7863bffbd42)
basis_file(transcoder/basisu_astc_hdr_core.h ec31bcf53d56804d43c434b81a81beb15204c437e9447c9fa29d5834ea01d795)
basis_file(transcoder/basisu_astc_helpers.h 4a11d2065286221db2216b89facf70a2c012e2da280ad7e1df8f9ce31f6a4f01)
basis_file(transcoder/basisu_containers.h c75d5121309edd787459dd12802f0cc7869a04a27060d97fd20c91ff20d15ead)
basis_file(transcoder/basisu_containers_impl.h e3a1d12fb7e9ed76fd162cac6adaac2a6c7b0b6dd4236e7cb0fe957c5660d2ca)
basis_file(transcoder/basisu_file_headers.h dd580a30d3a5acffdcc8da699415c2d7b7c3b9e84cb3f41225e3904d7940db0e)
basis_file(transcoder/basisu_transcoder.cpp 25f3c0549f80b3b3c5002ec6be2385139b6e80b153bc29a979d4ed2d6fc082fd)
basis_file(transcoder/basisu_transcoder.h 211d88019398154db054c0a3348b450b941547f3dc2add5687a0f93850578746)
basis_file(transcoder/basisu_transcoder_internal.h 2c425e649a383c80dc79f9988fc3720231642609e68a96f60dcd43a0e96ab401)
basis_file(transcoder/basisu_transcoder_tables_astc.inc 7dd41c648d3ed8e7d511eb4af865669c4dd50b8ecead62a68fca471138c46e1a)
basis_file(transcoder/basisu_transcoder_tables_astc_0_255.inc f41acb498be64349c48600e965664f4bec1161781169e3ec3411827c490ef4f8)
basis_file(transcoder/basisu_transcoder_tables_bc7_m5_alpha.inc 4d713b839594f429d95f329d60f8ad495e932619111b5dfddffb688e3634b495)
basis_file(transcoder/basisu_transcoder_tables_bc7_m5_color.inc e6f63d3ebce0ac84d801ec54614b6a4eeda3be3e994f3abbfc732377cfe5a531)
basis_file(transcoder/basisu_transcoder_uastc.h 9f8fa061e1f6e9ae1169b091b6040271a1baf1f426557e3635d73cc408ead81d)

add_library(raysynapse-basis-transcoder STATIC "${BASIS_ROOT}/transcoder/basisu_transcoder.cpp")
target_include_directories(raysynapse-basis-transcoder SYSTEM PUBLIC "$<BUILD_INTERFACE:${BASIS_ROOT}/transcoder>")
target_compile_definitions(raysynapse-basis-transcoder PUBLIC
    BASISD_SUPPORT_KTX2=0
    BASISD_SUPPORT_KTX2_ZSTD=0
    BASISD_SUPPORT_DXT1=0
    BASISD_SUPPORT_DXT5A=0
    BASISD_SUPPORT_PVRTC1=0
    BASISD_SUPPORT_PVRTC2=0
    BASISD_SUPPORT_ATC=0
    BASISD_SUPPORT_FXT1=0
    BASISD_SUPPORT_BC7=1
    BASISD_SUPPORT_BC7_MODE5=1
    BASISD_SUPPORT_ASTC=1
    BASISD_SUPPORT_ETC2_EAC_A8=1
    BASISD_SUPPORT_UASTC=1
    BASISU_NO_ITERATOR_DEBUG_LEVEL=1)
if(MSVC)
    target_compile_options(raysynapse-basis-transcoder PRIVATE /W0)
else()
    target_compile_options(raysynapse-basis-transcoder PRIVATE -fno-strict-aliasing -w)
endif()
set(RAYSYNAPSE_BASIS_LICENSE "${BASIS_ROOT}/LICENSE" CACHE INTERNAL "Path to fetched Basis Universal license")
