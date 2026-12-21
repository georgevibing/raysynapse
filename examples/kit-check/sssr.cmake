# SPDX-License-Identifier: MIT
# D3D12 comparison in this test executable only. No installed targets.
include(FetchContent)
function(kit_check_sssr)
    if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR EMSCRIPTEN OR KIT_CHECK_FSR2 OR KIT_CHECK_COST)
        message(FATAL_ERROR "KIT_CHECK_SSSR requires a separate Windows x64 MSVC build without KIT_CHECK_FSR2 or KIT_CHECK_COST.")
    endif()
    get_target_property(device engine-device SOURCE_DIR)
    file(READ "${device}/shaders/transport.slang" cameraSource)
    if(NOT cameraSource MATCHES "traced=reflectTrace")
        message(FATAL_ERROR
            "The SSSR comparison needs the frozen camera pass. From the repository root, run "
            "'git archive -o out/sssr-base.tar 9a86bf2 engine', extract into out/sssr-base and configure "
            "a fresh build with -DRAYSYNAPSE_ROOT=out/sssr-base. See examples/kit-check/README.md.")
    endif()
    FetchContent_Declare(kit_amd
        URL https://codeload.github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/tar.gz/c6efa6bf7f2027b3ec94f28578bb5965eabb9e55
        URL_HASH SHA256=eff7e8e371b2d461b980f8c75583133f771e940ed7aa00779dbbaf6dd2f88746
        SOURCE_SUBDIR sdk/include)
    # Fetch before the SDK-specific platform scope. Ninja's independent
    # download project cannot take a Visual Studio generator platform.
    FetchContent_MakeAvailable(kit_amd)
    set(FFX_API_BACKEND DX12_X64)
    # Keep the caller's toolchain. The standalone SDK would force a VS
    # platform into the parent cache, invalid for Ninja.
    set(_TOOLCHAIN_ TRUE)
    enable_language(C)
    set(CMAKE_GENERATOR_PLATFORM x64)
    set(FFX_API_DX12 ON)
    set(FFX_SSSR ON)
    set(FFX_DENOISER ON)
    set(FFX_BUILD_AS_DLL OFF)
    set(CMAKE_EXE_LINKER_FLAGS "/machine:x64")
    # 1.1.4 also lists the output variable names as dependencies alongside
    # the generated permutation headers. Supply the two named aggregates.
    add_custom_target(DENOISER_PERMUTATION_OUTPUTS)
    add_custom_target(SSSR_PERMUTATION_OUTPUTS)
    set(sdk "${kit_amd_SOURCE_DIR}/sdk")
    add_subdirectory("${sdk}" "${kit_amd_BINARY_DIR}" EXCLUDE_FROM_ALL)
    set(generated "${CMAKE_CURRENT_BINARY_DIR}/kit-sssr")
    file(MAKE_DIRECTORY "${generated}")
    configure_file("${sdk}/LICENSE.txt" "${generated}/FidelityFX-LICENSE.txt" COPYONLY)
    configure_file("${sdk}/include/FidelityFX/host/backends/dx12/license.txt" "${generated}/D3DX12-LICENSE.txt" COPYONLY)
    foreach(target IN ITEMS ffx_sssr_x64 ffx_denoiser_x64 ffx_backend_dx12_x64)
        set_target_properties(${target} PROPERTIES
            ARCHIVE_OUTPUT_DIRECTORY_DEBUG "${generated}"
            ARCHIVE_OUTPUT_DIRECTORY_RELEASE "${generated}"
            ARCHIVE_OUTPUT_DIRECTORY_RELWITHDEBINFO "${generated}")
    endforeach()
    # Omit the optional PIX capture dependency, including its import library.
    set(backend "${sdk}/src/backends/dx12/ffx_dx12.cpp")
    file(READ "${backend}" dx12)
    string(REPLACE "#define ENABLE_PIX_CAPTURES 1" "" dx12 "${dx12}")
    file(CONFIGURE OUTPUT "${generated}/ffx_dx12.cpp" CONTENT "${dx12}" @ONLY)
    set_source_files_properties("${backend}" TARGET_DIRECTORY ffx_backend_dx12_x64 PROPERTIES HEADER_FILE_ONLY TRUE)
    # PIX-only parameters become unused with instrumentation removed.
    set_source_files_properties("${generated}/ffx_dx12.cpp" TARGET_DIRECTORY ffx_backend_dx12_x64
        PROPERTIES COMPILE_OPTIONS /wd4100)
    target_sources(ffx_backend_dx12_x64 PRIVATE "${generated}/ffx_dx12.cpp")
    set_target_properties(ffx_backend_dx12_x64 PROPERTIES LINK_LIBRARIES dxgi INTERFACE_LINK_LIBRARIES dxgi)
    target_link_libraries(engine-device PRIVATE ffx_sssr_x64 ffx_backend_dx12_x64)

    # Instrument private copies of the camera pass and backend. Fail closed if
    # their layout changes. No reference code or shaders in the installed engine.
    set(d3d "${device}/d3d12")
    set(local "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
    set(source "${device}/shaders/transport.slang")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${source}" "${d3d}/transport.cpp" "${local}/sssr-scene.slang")
    set(code "${cameraSource}")
    file(READ "${local}/sssr-scene.slang" capture)
    kit_sssr_insert("float4 motion:SV_Target1;" [=[
    float4 motion:SV_Target1;
    float4 surfaceData:SV_Target2;
    float4 response:SV_Target3;]=])
    kit_sssr_insert("Result inspection;" "Result inspection = (Result)0;")
    kit_sssr_insert("Result source;" "Result source = (Result)0;")
    kit_sssr_insert("float4 traced=0;" "${capture}\n    float4 traced=0;")
    kit_sssr_insert("[branch] if(a.detail.w==0 && !meter) traced=reflectTrace(i.position,s.n,v,s.rough,i.clip.xy);" "")
    kit_sssr_insert("o.hdr=float4(min(light,65000),s.base.a);" [=[
    o.hdr=float4(min(light,65000),s.base.a);
    o.surfaceData=float4(s.n,s.rough);
    #ifdef VOLUME_FOG
    response*=volume.a;
    #endif
    o.response=float4(response,0);]=])
    file(CONFIGURE OUTPUT "${generated}/camera.slang" CONTENT "${code}" @ONLY)
    set(flags -I "${device}/shaders")
    engine_shader(camera "${generated}" kit-sssr-scene-ps "${generated}/camera.slang" psScene fragment
                   ${flags} -DPHOTOMETRIC -DREFLECT=1)
    set(shaders "${camera}")
    foreach(count IN ITEMS 1 4)
        engine_shader(prepare "${generated}" kit-sssr-input-${count} "${local}/sssr.slang"
            prepare compute -DCOUNT=${count})
        engine_shader(apply "${generated}" kit-sssr-apply-${count} "${local}/sssr.slang"
            apply fragment -DCOUNT=${count} -DAPPLY=1)
        list(APPEND shaders "${prepare}" "${apply}")
    endforeach()
    engine_shader(cube "${generated}" kit-sssr-cube "${local}/sssr.slang" cube compute -DCUBE=1)
    list(APPEND shaders "${cube}")
    add_custom_target(kit-sssr-shaders DEPENDS ${shaders})
    set_property(TARGET kit-sssr-shaders PROPERTY FILES "${shaders}")
    engine_stage_shaders(kit-check kit-sssr-shaders)

    set(source "${d3d}/transport.cpp")
    file(READ "${source}" code)
    kit_sssr_insert("namespace engine::gpu {" "#include \"sssr.hpp\"\nnamespace engine::gpu {")
    kit_sssr_insert("d3d12::Context context;" "d3d12::Context context;\n    kit_sssr::Views references;")
    kit_sssr_insert("reverse = quality.reversedDepth;" [=[
        reverse = quality.reversedDepth;
        readableDepth = quality.screenReflections;]=])
    kit_sssr_insert("ps(pixel(passName, grid))" [=[ps(reflect ? dir / "kit-sssr-scene-ps.dxil" : pixel(passName, grid))]=])
    kit_sssr_insert("opaque[side] = build(ctx, desc);\n            if (filter)" [=[
            if (reflect) {
                if (scene != "scene" || !grid.empty() || !quality.shaders.empty() || quality.lobes ||
                    quality.temporalScale != TemporalScale::off)
                    throw std::invalid_argument("AMD SSSR reference expects kit-check --reflections cameras");
                desc.NumRenderTargets = 4;
                desc.RTVFormats[2] = desc.RTVFormats[3] = HDR_FORMAT;
            }
            opaque[side] = build(ctx, desc);
            if (filter)]=])
    kit_sssr_insert("c.march.w = float(ReflectionPass::levels(viewWidth, viewHeight));" [=[
            c.limits.x = effects.reflections; // SSSR uses this frame, including after a cut.
            c.march.w = float(ReflectionPass::levels(viewWidth, viewHeight));]=])
    kit_sssr_insert("start(HDR, 0, glm::vec4(0));" [=[
        start(HDR, 0, glm::vec4(0));
        auto* reference = reflect.ready()
            ? &references.begin(context, list, shaderDirectory, outputSlot, packet.effectCut, reverse,
                surface(*raster, HDR, offscreen), surface(*raster, MOTION, offscreen),
                offscreen ? offscreen->images[TargetView::DEPTH] : raster->window.depth, environment,
                rtv(HDR), rtv(MOTION), offscreen ? offscreen->dsv.cpu(0) : dsv.cpu(raster->dsv))
            : nullptr;]=])
    kit_sssr_insert("if (fogged) // The background has no surface to carry the fog in front of it." [=[
        if (reference) {
            if (!packet.transparent.empty())
                throw std::invalid_argument("AMD SSSR reference requires opaque inputs");
            auto color = rtv(HDR);
            auto depth = offscreen ? offscreen->dsv.cpu(0) : dsv.cpu(raster->dsv);
            list.OMSetRenderTargets(2, &color, TRUE, &depth);
        }
        if (fogged)]=])
    kit_sssr_insert("finish(HDR);" [=[
        finish(HDR);
        if (reference && reflecting) {
            reference->record(list, outputSlot, frame, packet.camera, effects, rtv(HDR));
            list.SetDescriptorHeaps(1, heaps);
        }]=])
    file(CONFIGURE OUTPUT "${generated}/transport.cpp" CONTENT "${code}" @ONLY)
    set_source_files_properties("${source}" TARGET_DIRECTORY engine-device PROPERTIES HEADER_FILE_ONLY TRUE)
    target_sources(engine-device PRIVATE "${generated}/transport.cpp")
    set_source_files_properties("${generated}/transport.cpp" TARGET_DIRECTORY engine-device
        PROPERTIES INCLUDE_DIRECTORIES "${d3d};${local};${generated}")
endfunction()

function(kit_sssr_insert old new)
    string(FIND "${code}" "${old}" first)
    string(FIND "${code}" "${old}" last REVERSE)
    if(first EQUAL -1 OR NOT first EQUAL last)
        message(FATAL_ERROR "Update the kit SSSR adapter for ${source}. Expected exactly one ${old}")
    endif()
    string(REPLACE "${old}" "${new}" next "${code}")
    set(code "${next}" PARENT_SCOPE)
endfunction()
