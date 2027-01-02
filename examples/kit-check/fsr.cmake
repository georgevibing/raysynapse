# SPDX-License-Identifier: MIT
# FSR 2 as a reference in comparison builds. Do not use it in a packaged player.
include(FetchContent)
function(kit_check_fsr)
    if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR EMSCRIPTEN)
        message(FATAL_ERROR "KIT_CHECK_FSR2 requires a Windows x64 MSVC build. Disable it for ordinary kit-check.")
    endif()
    FetchContent_Declare(kit_fsr2
        URL https://codeload.github.com/GPUOpen-Effects/FidelityFX-FSR2/tar.gz/1680d1edd5c034f88ebbbb793d8b88f8842cf804
        URL_HASH SHA256=19df8378ea882d437a6d61eeaa1c50b7e091fe409dd3029be8f0d819c7a89d75
        SOURCE_SUBDIR src/ffx-fsr2-api)
    set(FFX_FSR2_API_DX12 ON)
    set(FFX_FSR2_API_VK OFF)
    set(FSR2_BUILD_AS_DLL OFF)
    # AMD's subdirectory checks this literal spelling even with Ninja.
    set(CMAKE_EXE_LINKER_FLAGS "/machine:x64")
    FetchContent_MakeAvailable(kit_fsr2)
    foreach(target IN ITEMS ffx_fsr2_api_x64 ffx_fsr2_api_dx12_x64)
        set_target_properties(${target} PROPERTIES
            ARCHIVE_OUTPUT_DIRECTORY_DEBUG "${kit_fsr2_BINARY_DIR}"
            ARCHIVE_OUTPUT_DIRECTORY_RELEASE "${kit_fsr2_BINARY_DIR}")
    endforeach()
    set(api "${kit_fsr2_SOURCE_DIR}/src/ffx-fsr2-api")
    configure_file("${kit_fsr2_SOURCE_DIR}/LICENSE.txt" "${CMAKE_CURRENT_BINARY_DIR}/FSR2-LICENSE.txt" COPYONLY)
    configure_file("${api}/dx12/license.txt" "${CMAKE_CURRENT_BINARY_DIR}/D3DX12-LICENSE.txt" COPYONLY)
    target_include_directories(raysynapse-device PRIVATE "${api}")
    target_link_libraries(raysynapse-device PRIVATE ffx_fsr2_api_x64 ffx_fsr2_api_dx12_x64 d3dcompiler)

    # Compile a patched copy of the backend in this test build only. kit_fsr_insert() stops the configuration when a
    # marker has changed. Otherwise the comparison would measure the unpatched pass.
    get_target_property(device_dir raysynapse-device SOURCE_DIR)
    set(d3d "${device_dir}/d3d12")
    set(source "${d3d}/transport.cpp")
    set(local "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    set(generated "${CMAKE_CURRENT_BINARY_DIR}/kit-fsr2")
    file(MAKE_DIRECTORY "${generated}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
    file(READ "${source}" code)
    kit_fsr_insert("namespace raysynapse::gpu {" "#include \"fsr.hpp\"\nnamespace raysynapse::gpu {")
    kit_fsr_insert("struct Pipeline::Impl : d3d12::Card, passes::EffectSet<d3d12::EffectContext> {" "struct Pipeline::Impl : d3d12::Card, passes::EffectSet<d3d12::EffectContext> {\n    kit_fsr::Views references;")
    kit_fsr_insert("reverse = quality.reversedDepth;" [=[
        reverse = quality.reversedDepth;
        readableDepth |= quality.temporalScale != TemporalScale::off && quality.sceneSamples == 1;]=])
    # The frame constants that Direct3D 12 passes to the shared post-processing step. The reference replaces the scene
    # colour here, before that step records commands, and returns the constants for the stock resolve.
    kit_fsr_insert(".frame = EffectContext::Source{.resource = slot.upload}," [=[
                .frame = [&] {
                    EffectContext::Source constants{.resource = slot.upload};
                    if (delivery.resolve == mx::Resolve::stock && resolving == po::Resolve::stock &&
                        packet.temporal.scale != TemporalScale::off && raster->profile.sceneSamples == 1) {
                        auto& depth = offscreen ? offscreen->images[TargetView::DEPTH] : raster->window.depth;
                        constants.resource = references.resolve(context, list, outputSlot, offscreen ? offscreen->cursor : cursor,
                            surface(*raster, HDR, offscreen), surface(*raster, MOTION, offscreen), depth,
                            frame, packet.camera, reverse, packet.view.reset || packet.hostCut, viewWidth, viewHeight);
                    }
                    return constants;
                }(),]=])
    file(CONFIGURE OUTPUT "${generated}/transport.cpp" CONTENT "${code}" @ONLY)
    set_source_files_properties("${source}" TARGET_DIRECTORY raysynapse-device PROPERTIES HEADER_FILE_ONLY TRUE)
    find_program(KIT_FSR_FXC fxc REQUIRED)
    add_custom_command(OUTPUT "${generated}/prepare.h"
        COMMAND "${KIT_FSR_FXC}" /nologo /T cs_5_1 /E prepare /Vn kitFsrPrepare /Fh "${generated}/prepare.h"
                "${local}/fsr-prepare.hlsl"
        DEPENDS "${local}/fsr-prepare.hlsl" VERBATIM)
    add_custom_target(kit-fsr-prepare DEPENDS "${generated}/prepare.h")
    add_dependencies(raysynapse-device kit-fsr-prepare)
    target_sources(raysynapse-device PRIVATE "${generated}/transport.cpp")
    set_source_files_properties("${generated}/transport.cpp" TARGET_DIRECTORY raysynapse-device
        PROPERTIES INCLUDE_DIRECTORIES "${d3d};${local};${generated}")
endfunction()

function(kit_fsr_insert marker replacement)
    string(FIND "${code}" "${marker}" first)
    string(FIND "${code}" "${marker}" last REVERSE)
    if(first EQUAL -1 OR NOT first EQUAL last)
        message(FATAL_ERROR "Update the kit FSR2 adapter for ${source}. Expected exactly one ${marker}")
    endif()
    string(REPLACE "${marker}" "${replacement}" changed "${code}")
    set(code "${changed}" PARENT_SCOPE)
endfunction()
