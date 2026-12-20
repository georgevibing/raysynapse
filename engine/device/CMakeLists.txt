add_library(engine-device STATIC lighting.cpp indirect.cpp diffuse.cpp transport.cpp transcode.cpp)
add_library(engine::device ALIAS engine-device)
target_link_libraries(engine-device PUBLIC engine::render)
if(ENGINE_BASIS_TRANSCODER)
    include(basis.cmake)
    target_link_libraries(engine-device PRIVATE engine-basis-transcoder)
    target_compile_definitions(engine-device PUBLIC ENGINE_BASIS_TRANSCODER=1)
endif()
if(ENGINE_MATERIAL_MAPS)
    target_compile_definitions(engine-device PUBLIC ENGINE_MATERIAL_MAPS=1)
endif()
if(EMSCRIPTEN)
    target_sources(engine-device PRIVATE webgpu/transport.cpp)
    add_subdirectory(webgpu)
elseif(WIN32)
    target_sources(engine-device PRIVATE d3d12/transport.cpp)
    add_subdirectory(d3d12)
else()
    message(FATAL_ERROR "The optional device requires Windows D3D12 or Emscripten WebGPU")
endif()

include(compile.cmake)
set(forward "${CMAKE_CURRENT_SOURCE_DIR}/shaders/forward.slang")
set(dir "${CMAKE_CURRENT_BINARY_DIR}/shaders")
engine_shader(vs "${dir}" forward-vs "${forward}" vsMain vertex)
engine_shader(ps "${dir}" forward-ps "${forward}" psMain fragment)
add_custom_target(engine-forward-shaders DEPENDS "${vs}" "${ps}")
set_property(TARGET engine-forward-shaders PROPERTY FILES "${vs};${ps}")
# HUD composition for Device::present and Pipeline::setHud. Loaded on first use.
engine_shader(hudVS "${dir}" hud-vs "${CMAKE_CURRENT_SOURCE_DIR}/shaders/hud.slang" vsHud vertex)
engine_shader(hudPS "${dir}" hud-ps "${CMAKE_CURRENT_SOURCE_DIR}/shaders/hud.slang" psHud fragment)
add_custom_target(engine-hud-shaders DEPENDS "${hudVS}" "${hudPS}")
set_property(TARGET engine-hud-shaders PROPERTY FILES "${hudVS};${hudPS}")
engine_shader(bend "${dir}" bend "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bend.slang" bendVertices compute)
add_custom_target(engine-bend-shaders DEPENDS "${bend}")
set_property(TARGET engine-bend-shaders PROPERTY FILES "${bend}")
# Opt-in compute programs. Only hosts that call the staging functions below
# compile and ship them.
engine_shader(skin "${dir}" skin "${CMAKE_CURRENT_SOURCE_DIR}/shaders/skin.slang" skinVertices compute)
add_custom_target(engine-skinning-shaders DEPENDS "${skin}")
set_property(TARGET engine-skinning-shaders PROPERTY FILES "${skin}")
engine_shader(cull "${dir}" cull "${CMAKE_CURRENT_SOURCE_DIR}/shaders/cull.slang" cullMain compute)
add_custom_target(engine-culling-shaders DEPENDS "${cull}")
set_property(TARGET engine-culling-shaders PROPERTY FILES "${cull}")
set(advanced "${CMAKE_CURRENT_SOURCE_DIR}/shaders/transport.slang")
set(resolve "${CMAKE_CURRENT_SOURCE_DIR}/shaders/resolve.slang")
set(passes)
foreach(pass IN ITEMS Light Scene Resolve)
    set(source "${advanced}")
    if(pass STREQUAL "Resolve")
        set(source "${resolve}")
    endif()
    string(TOLOWER "${pass}" stem)
    engine_shader(vs "${dir}" ${stem}-vs "${source}" vs${pass} vertex)
    engine_shader(ps "${dir}" ${stem}-ps "${source}" ps${pass} fragment)
    list(APPEND passes "${vs}" "${ps}")
endforeach()
if(NOT EMSCRIPTEN)
    engine_shader(ray "${dir}" ray-ps "${advanced}" psScene fragment -DRAY=1)
    list(APPEND passes "${ray}")
endif()
# Keep the stock shaders unchanged. Only the native photometric scene
# needs a separate vertex program to control clip-space contraction.
set(physical)
set(diffuse "${CMAKE_CURRENT_SOURCE_DIR}/shaders/diffuse.slang")
engine_shader(seed "${dir}" diffuse-seed "${diffuse}" captureDiffuse compute)
engine_shader(step "${dir}" diffuse-step "${diffuse}" propagateDiffuse compute -DDIFFUSE_STEP=1)
engine_shader(back "${dir}" diffuse-return "${diffuse}" propagateDiffuse compute)
engine_shader(smooth "${dir}" diffuse-filter "${diffuse}" filterDiffuse compute)
set(gridPrograms "${seed}" "${step}" "${back}" "${smooth}")
if(NOT EMSCRIPTEN)
    engine_shader(trace "${dir}" diffuse-trace "${diffuse}" captureDiffuse compute -DDIFFUSE_QUERY=1)
    list(APPEND gridPrograms "${trace}")
endif()
add_custom_target(engine-grid-shaders DEPENDS ${gridPrograms})
set_property(TARGET engine-grid-shaders PROPERTY FILES "${gridPrograms}")
foreach(pass IN ITEMS Light Scene Resolve)
    set(source "${advanced}")
    if(pass STREQUAL "Resolve")
        set(source "${resolve}")
    endif()
    string(TOLOWER "${pass}" stem)
    engine_shader(ps "${dir}" physical-${stem}-ps "${source}" ps${pass} fragment -DPHOTOMETRIC=1)
    list(APPEND physical "${ps}")
endforeach()
if(NOT EMSCRIPTEN)
    engine_shader(ray "${dir}" physical-ray-ps "${advanced}" psScene fragment -DPHOTOMETRIC=1 -DRAY=1)
    engine_shader(camera "${dir}" physical-scene-vs "${advanced}" vsScene vertex -DPRECISE_CAMERA=1)
    list(APPEND physical "${ray}" "${camera}")
endif()
engine_shader(ms "${dir}" physical-resolve4-ps "${resolve}" psResolve fragment -DPHOTOMETRIC=1 -DFOUR_SAMPLES=1)
# Separate pixel program. Ordinary packages retain their original profiles.
engine_shader(joint "${dir}" physical-joint-ps "${advanced}" psScene fragment -DPHOTOMETRIC=1 -DJOINT_FILTER=1)
add_custom_target(engine-joint-filtering-shaders DEPENDS "${joint}")
set_property(TARGET engine-joint-filtering-shaders PROPERTY FILES "${joint}")
# TEXCOORD6 changes meaning in this profile. Stage the matching pair together,
# including both pixel programs for automatic DXR fallback on Windows.
set(motionCameraOptions -DDIFFERENTIAL_MOTION=1)
if(NOT EMSCRIPTEN)
    list(APPEND motionCameraOptions -DPRECISE_CAMERA=1)
endif()
engine_shader(motionCamera "${dir}" physical-motion-scene-vs "${advanced}" vsScene vertex ${motionCameraOptions})
engine_shader(motionScene "${dir}" physical-motion-scene-ps "${advanced}" psScene fragment
              -DPHOTOMETRIC=1 -DDIFFERENTIAL_MOTION=1)
set(motionPrograms "${motionCamera}" "${motionScene}")
if(NOT EMSCRIPTEN)
    engine_shader(motionRay "${dir}" physical-motion-ray-ps "${advanced}" psScene fragment
                  -DPHOTOMETRIC=1 -DDIFFERENTIAL_MOTION=1 -DRAY=1)
    list(APPEND motionPrograms "${motionRay}")
endif()
add_custom_target(engine-differential-motion-shaders DEPENDS ${motionPrograms})
set_property(TARGET engine-differential-motion-shaders PROPERTY FILES "${motionPrograms}")
set(page "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shadow-pages.slang")
engine_shader(pageVS "${dir}" page-vs "${page}" vsPage vertex -DPAGE_CAST=1)
engine_shader(pagePS "${dir}" page-ps "${page}" psPage fragment -DPAGE_CAST=1)
# Only page receivers need the extra centroid interpolant. Keep the
# non-page vertex signatures and precise native camera path unchanged.
set(pageCameraOptions -DSHADOW_PAGES=1 -DPHOTOMETRIC=1)
if(NOT EMSCRIPTEN)
    list(APPEND pageCameraOptions -DPRECISE_CAMERA=1)
endif()
engine_shader(pageCamera "${dir}" pages-scene-vs "${advanced}" vsScene vertex ${pageCameraOptions})
engine_shader(receiver "${dir}" physical-pages-ps "${advanced}" psScene fragment -DPHOTOMETRIC=1 -DSHADOW_PAGES=1)
engine_shader(center "${dir}" physical-center-pages-ps "${advanced}" psScene fragment
              -DPHOTOMETRIC=1 -DSHADOW_PAGES=1 -DCENTER_PAGES=1)
list(APPEND physical "${ms}" "${pageVS}" "${pagePS}" "${center}")
# The same centre receiver with cheaper filters. See PageFilter in pipeline.hpp.
engine_shader(compact "${dir}" physical-compact-pages-ps "${advanced}" psScene fragment
              -DPHOTOMETRIC=1 -DSHADOW_PAGES=1 -DCENTER_PAGES=1 -DPAGE_FILTER=1)
engine_shader(hard "${dir}" physical-hard-pages-ps "${advanced}" psScene fragment
              -DPHOTOMETRIC=1 -DSHADOW_PAGES=1 -DCENTER_PAGES=1 -DPAGE_FILTER=2)
add_custom_target(engine-page-filter-shaders DEPENDS "${compact}" "${hard}")
set_property(TARGET engine-page-filter-shaders PROPERTY FILES "${compact}" "${hard}")
# Keep optional shader files out of ordinary native and browser packages.
function(engine_refinement_shaders target)
    add_custom_target(${target}-refinement DEPENDS ${ARGN})
    set_property(TARGET ${target}-refinement PROPERTY FILES "${ARGN}")
endfunction()
engine_refinement_shaders(engine-photometric-shaders "${pageCamera}" "${receiver}")
# Compile coverage only for the colour pass. Neither single-sample
# shadow maps nor the default pixel programs change sample frequency.
function(engine_cutout_shaders prefix)
    set(programs)
    foreach(pass IN ITEMS scene pages ray)
        set(extra)
        if(pass STREQUAL "pages")
            set(extra -DSHADOW_PAGES=1)
        elseif(pass STREQUAL "ray")
            if(EMSCRIPTEN)
                continue()
            endif()
            set(extra -DRAY=1)
        endif()
        engine_shader(ps "${dir}" ${prefix}-coverage-${pass}-ps "${advanced}" psScene fragment
            -DPHOTOMETRIC=1 -DSAMPLE_CUTOUTS=1 ${extra} ${ARGN})
        if(pass STREQUAL "pages")
            engine_refinement_shaders(engine-${prefix}-cutout-shaders "${ps}")
            engine_shader(ps "${dir}" ${prefix}-coverage-center-pages-ps "${advanced}" psScene fragment
                -DPHOTOMETRIC=1 -DSAMPLE_CUTOUTS=1 ${extra} -DCENTER_PAGES=1 ${ARGN})
        endif()
        list(APPEND programs "${ps}")
    endforeach()
    add_custom_target(engine-${prefix}-cutout-shaders DEPENDS ${programs})
    set_property(TARGET engine-${prefix}-cutout-shaders PROPERTY FILES "${programs}")
endfunction()
engine_cutout_shaders(physical)
add_custom_target(engine-photometric-shaders DEPENDS ${physical})
set_property(TARGET engine-photometric-shaders PROPERTY FILES "${physical}")
# Atmospheric profiles use a separate immutable atlas. Consumers pay for
# these permutations only when staging them explicitly.
set(sky)
foreach(pass IN ITEMS Light Scene Resolve)
    set(source "${advanced}")
    if(pass STREQUAL "Resolve")
        set(source "${resolve}")
    endif()
    string(TOLOWER "${pass}" stem)
    engine_shader(ps "${dir}" atmosphere-${stem}-ps "${source}" ps${pass} fragment -DPHOTOMETRIC=1 -DATMOSPHERE=1)
    list(APPEND sky "${ps}")
endforeach()
if(NOT EMSCRIPTEN)
    engine_shader(ray "${dir}" atmosphere-ray-ps "${advanced}" psScene fragment -DPHOTOMETRIC=1 -DATMOSPHERE=1 -DRAY=1)
    list(APPEND sky "${ray}")
endif()
engine_shader(ms "${dir}" atmosphere-resolve4-ps "${resolve}" psResolve fragment -DPHOTOMETRIC=1 -DATMOSPHERE=1 -DFOUR_SAMPLES=1)
engine_shader(receiver "${dir}" atmosphere-pages-ps "${advanced}" psScene fragment -DPHOTOMETRIC=1 -DATMOSPHERE=1 -DSHADOW_PAGES=1)
engine_refinement_shaders(engine-atmosphere-shaders "${receiver}")
engine_shader(center "${dir}" atmosphere-center-pages-ps "${advanced}" psScene fragment
              -DPHOTOMETRIC=1 -DATMOSPHERE=1 -DSHADOW_PAGES=1 -DCENTER_PAGES=1)
list(APPEND sky "${ms}" "${center}")
engine_cutout_shaders(atmosphere -DATMOSPHERE=1)
add_custom_target(engine-atmosphere-shaders DEPENDS ${sky})
set_property(TARGET engine-atmosphere-shaders PROPERTY FILES "${sky}")

# Output pass: automatic exposure and HDR display. The resolve writes linear
# colour for it instead of display codes. Staged only by engine_stage_output.
set(output "${CMAKE_CURRENT_SOURCE_DIR}/shaders/output.slang")
engine_shader(meter "${dir}" output-meter "${output}" meterScene compute -DMETER=1)
engine_shader(adapt "${dir}" output-adapt "${output}" adaptExposure compute -DADAPT=1)
engine_shader(outputVS "${dir}" output-vs "${output}" vsOutput vertex -DDISPLAY=1)
engine_shader(outputPS "${dir}" output-ps "${output}" psOutput fragment -DDISPLAY=1)
set(outputs "${meter}" "${adapt}" "${outputVS}" "${outputPS}")
foreach(profile IN ITEMS physical atmosphere)
    set(flags -DPHOTOMETRIC=1 -DLINEAR_OUTPUT=1)
    if(profile STREQUAL "atmosphere")
        list(APPEND flags -DATMOSPHERE=1)
    endif()
    engine_shader(one "${dir}" ${profile}-linear-resolve-ps "${resolve}" psResolve fragment ${flags})
    engine_shader(four "${dir}" ${profile}-linear-resolve4-ps "${resolve}" psResolve fragment ${flags} -DFOUR_SAMPLES=1)
    list(APPEND outputs "${one}" "${four}")
endforeach()
add_custom_target(engine-output-shaders DEPENDS ${outputs})
set_property(TARGET engine-output-shaders PROPERTY FILES "${outputs}")
# Bloom pyramid of the output pass. Staged only by engine_stage_bloom.
set(bloom "${CMAKE_CURRENT_SOURCE_DIR}/shaders/bloom.slang")
engine_shader(bloomDown "${dir}" bloom-down "${bloom}" bloomDown compute)
engine_shader(bloomUp "${dir}" bloom-up "${bloom}" bloomUp compute)
add_custom_target(engine-bloom-shaders DEPENDS "${bloomDown}" "${bloomUp}")
set_property(TARGET engine-bloom-shaders PROPERTY FILES "${bloomDown};${bloomUp}")

# Same camera layouts and local-light storage. Only staged for indirect surface users.
set(indirectPrograms)
foreach(prefix IN ITEMS "" "occlusion-")
    set(flags -DPHOTOMETRIC=1 -DINDIRECT_SURFACES=1)
    if(prefix)
        list(APPEND flags -DOCCLUSION=1)
    endif()
    engine_shader(scene "${dir}" physical-indirect-${prefix}scene-ps "${advanced}" psScene fragment ${flags})
    engine_shader(pages "${dir}" physical-indirect-${prefix}center-pages-ps "${advanced}" psScene fragment
                  ${flags} -DSHADOW_PAGES=1 -DCENTER_PAGES=1)
    list(APPEND indirectPrograms "${scene}" "${pages}")
endforeach()
add_custom_target(engine-indirect-shaders DEPENDS ${indirectPrograms})
set_property(TARGET engine-indirect-shaders PROPERTY FILES "${indirectPrograms}")

function(engine_stage_indirect_light target)
    engine_stage_shaders(${target} engine-indirect-shaders)
    set_property(TARGET ${target} PROPERTY ENGINE_INDIRECT_STAGED TRUE)
    _engine_stage_reflected_indirect(${target})
endfunction()

# Only hosts that stage both features need these camera programs. No extra bindings.
engine_shader(returnScene "${dir}" physical-reflect-indirect-scene-ps "${advanced}" psScene fragment
              -DPHOTOMETRIC=1 -DREFLECT=1 -DINDIRECT_SURFACES=1)
engine_shader(returnPages "${dir}" physical-reflect-indirect-center-pages-ps "${advanced}" psScene fragment
              -DPHOTOMETRIC=1 -DREFLECT=1 -DINDIRECT_SURFACES=1 -DSHADOW_PAGES=1 -DCENTER_PAGES=1)
add_custom_target(engine-reflected-indirect-shaders DEPENDS "${returnScene}" "${returnPages}")
set_property(TARGET engine-reflected-indirect-shaders PROPERTY FILES "${returnScene};${returnPages}")

function(_engine_stage_reflected_indirect target)
    get_target_property(diffuse ${target} ENGINE_INDIRECT_STAGED)
    get_target_property(specular ${target} ENGINE_REFLECTIONS_STAGED)
    get_target_property(staged ${target} ENGINE_REFLECTED_INDIRECT_STAGED)
    if(diffuse AND specular AND NOT staged)
        engine_stage_shaders(${target} engine-reflected-indirect-shaders)
        set_property(TARGET ${target} PROPERTY ENGINE_REFLECTED_INDIRECT_STAGED TRUE)
    endif()
endfunction()


# Material lobes: transmission, sheen, specular, ior and glTF anisotropy. Separate programs
# for lobed materials only, plus the scene-colour mip chain. Staged by engine_stage_lobes.
set(lobeOptions -DPHOTOMETRIC=1 -DLOBES=1)
engine_shader(lobeScene "${dir}" lobes-scene-ps "${advanced}" psScene fragment ${lobeOptions})
engine_shader(lobePages "${dir}" lobes-center-pages-ps "${advanced}" psScene fragment ${lobeOptions}
              -DSHADOW_PAGES=1 -DCENTER_PAGES=1)
# Transmissive lobed casters: the sun map and shadow pages keep 1 - transmission x (1 - metal).
engine_shader(lobeLight "${dir}" lobes-light-ps "${advanced}" psLight fragment -DPHOTOMETRIC=1 -DLOBE_SHADOW=1)
engine_shader(lobeCaster "${dir}" lobes-page-ps "${page}" psPage fragment -DPAGE_CAST=1 -DLOBE_SHADOW=1)
set(mip "${CMAKE_CURRENT_SOURCE_DIR}/shaders/lobes-mip.slang")
engine_shader(mipVS "${dir}" lobes-mip-vs "${mip}" vsMip vertex)
engine_shader(mipPS "${dir}" lobes-mip-ps "${mip}" psMip fragment)
engine_shader(copyPS "${dir}" lobes-copy-ps "${mip}" psCopy fragment)
engine_shader(copyMS "${dir}" lobes-copy-ms-ps "${mip}" psCopy fragment -DMULTISAMPLED=1)
set(lobePrograms "${lobeScene}" "${lobePages}" "${lobeLight}" "${lobeCaster}" "${mipVS}" "${mipPS}" "${copyPS}" "${copyMS}")
if(EMSCRIPTEN)
    engine_shader(lobePacked "${dir}" lobes-packed-scene-ps "${advanced}" psScene fragment ${lobeOptions} -DLOBE_PACKED=1)
    engine_shader(lobePackedPages "${dir}" lobes-packed-center-pages-ps "${advanced}" psScene fragment ${lobeOptions}
                  -DLOBE_PACKED=1 -DSHADOW_PAGES=1 -DCENTER_PAGES=1)
    list(APPEND lobePrograms "${lobePacked}" "${lobePackedPages}")
endif()
add_custom_target(engine-lobe-shaders DEPENDS ${lobePrograms})
set_property(TARGET engine-lobe-shaders PROPERTY FILES "${lobePrograms}")
# Screen-space reflections: the scene programs that trace the previous frame and its pyramid.
# Staged only by engine_stage_reflections. See docs/reflections.md.
set(pyramid "${CMAKE_CURRENT_SOURCE_DIR}/shaders/reflect-pyramid.slang")
engine_shader(reflectScene "${dir}" physical-reflect-scene-ps "${advanced}" psScene fragment
              -DPHOTOMETRIC=1 -DREFLECT=1)
engine_shader(reflectPages "${dir}" physical-reflect-center-pages-ps "${advanced}" psScene fragment
              -DPHOTOMETRIC=1 -DSHADOW_PAGES=1 -DCENTER_PAGES=1 -DREFLECT=1)
engine_shader(reflectFirst "${dir}" reflect-first "${pyramid}" reflectFirst compute)
engine_shader(reflectReduce "${dir}" reflect-reduce "${pyramid}" reflectReduce compute)
set(reflectPrograms "${reflectScene}" "${reflectPages}" "${reflectFirst}" "${reflectReduce}")
add_custom_target(engine-reflection-shaders DEPENDS ${reflectPrograms})
set_property(TARGET engine-reflection-shaders PROPERTY FILES "${reflectPrograms}")

# Ambient occlusion: horizon and filter programs for one and four scene samples.
# Staged only by engine_stage_ambient_occlusion. See docs/ambient-occlusion.md.
set(occlusion "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ambient-occlusion.slang")
set(occlusions)
foreach(suffix IN ITEMS "" 4)
    set(flags)
    if(suffix)
        set(flags -DFOUR_SAMPLES=1)
    endif()
    engine_shader(horizon "${dir}" ambient-occlusion-horizon${suffix} "${occlusion}" horizonPass compute
                  -DHORIZON=1 ${flags})
    engine_shader(filter "${dir}" ambient-occlusion-filter${suffix} "${occlusion}" filterPass compute
                  -DFILTER=1 ${flags})
    list(APPEND occlusions "${horizon}" "${filter}")
endforeach()
# Camera programs that read the field. Quality::ambientOcclusion selects them instead of the
# stock ones, which stay unchanged.
foreach(profile IN ITEMS physical atmosphere)
    set(flags -DPHOTOMETRIC=1 -DOCCLUSION=1)
    if(profile STREQUAL "atmosphere")
        list(APPEND flags -DATMOSPHERE=1)
    endif()
    engine_shader(scene "${dir}" ${profile}-occlusion-scene-ps "${advanced}" psScene fragment ${flags})
    engine_shader(center "${dir}" ${profile}-occlusion-center-pages-ps "${advanced}" psScene fragment ${flags}
                  -DSHADOW_PAGES=1 -DCENTER_PAGES=1)
    list(APPEND occlusions "${scene}" "${center}")
endforeach()
add_custom_target(engine-ambient-occlusion-shaders DEPENDS ${occlusions})
set_property(TARGET engine-ambient-occlusion-shaders PROPERTY FILES "${occlusions}")
# Volumetric fog: froxel lighting, integration and the background. Staged only by
# engine_stage_fog. The scene programs read its volume through one buffer binding.
# Its own folder, so a browser build preloads it with one short link option.
set(fog "${CMAKE_CURRENT_SOURCE_DIR}/shaders/fog-passes.slang")
set(fogDir "${CMAKE_CURRENT_BINARY_DIR}/fog-shaders")
engine_shader(fogInject "${fogDir}" fog-inject "${fog}" injectFog compute -DPHOTOMETRIC=1)
engine_shader(fogPages "${fogDir}" fog-pages-inject "${fog}" injectFog compute -DPHOTOMETRIC=1 -DSHADOW_PAGES=1
              -DCENTER_PAGES=1 -DPAGE_FILTER=2)
engine_shader(fogTemporal "${fogDir}" fog-temporal "${fog}" temporalFog compute -DPHOTOMETRIC=1)
engine_shader(fogIntegrate "${fogDir}" fog-integrate "${fog}" integrateFog compute -DPHOTOMETRIC=1)
engine_shader(fogSkyVS "${fogDir}" fog-sky-vs "${fog}" vsFogSky vertex -DPHOTOMETRIC=1 -DFOG_SKY=1)
engine_shader(fogSkyPS "${fogDir}" fog-sky-ps "${fog}" psFogSky fragment -DPHOTOMETRIC=1 -DFOG_SKY=1)
set(fogPrograms "${fogInject}" "${fogPages}" "${fogTemporal}" "${fogIntegrate}" "${fogSkyVS}" "${fogSkyPS}")
add_custom_target(engine-fog-shaders DEPENDS ${fogPrograms})
set_property(TARGET engine-fog-shaders PROPERTY FILES "${fogPrograms}")
set_property(TARGET engine-fog-shaders PROPERTY ENGINE_FOLDER "${fogDir}")

add_custom_target(engine-pipeline-shaders DEPENDS ${passes})
set_property(TARGET engine-pipeline-shaders PROPERTY FILES "${passes}")
if(PROJECT_IS_TOP_LEVEL)
    add_dependencies(engine-device engine-forward-shaders engine-hud-shaders engine-pipeline-shaders
                     engine-output-shaders engine-bloom-shaders engine-reflection-shaders
                     engine-ambient-occlusion-shaders)
endif()
if(BUILD_TESTING)
    add_executable(engine-device-tests tests.cpp)
    target_link_libraries(engine-device-tests PRIVATE engine::device)
    if(EMSCRIPTEN)
        set_property(TARGET engine-device-tests PROPERTY CXX_SCAN_FOR_MODULES OFF)
        target_link_options(engine-device-tests PRIVATE -sENVIRONMENT=node)
    endif()
    add_test(NAME engine-device-tests COMMAND engine-device-tests)
    add_executable(engine-transcode-tests transcode-tests.cpp)
    target_link_libraries(engine-transcode-tests PRIVATE engine::device)
    if(EMSCRIPTEN)
        set_property(TARGET engine-transcode-tests PROPERTY CXX_SCAN_FOR_MODULES OFF)
        target_link_options(engine-transcode-tests PRIVATE -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1)
    endif()
    add_test(NAME engine-transcode-tests COMMAND engine-transcode-tests)
endif()

# Stage the stock profile only for consumers that use it. A specialized host
# can link the same device primitives without shipping these two shaders.
# Stage the programs of the custom target `shaders` with `target`. Windows copies them into
# shaders/ beside the player. A browser build copies them into one engine-owned folder,
# <build>/<target>-shaders, preloaded as /shaders. That folder is emptied when the target links,
# so a program the host stops staging, or stages under a new name, is not preloaded. Keep no
# files of your own there.
function(engine_stage_shaders target shaders)
    get_target_property(files ${shaders} FILES)
    add_dependencies(${target} ${shaders})
    if(ARGC GREATER 2)
        if(NOT ARGC EQUAL 3 OR NOT ARGV2 STREQUAL "DIRECTIONAL_REFINEMENT")
            message(FATAL_ERROR "Expected optional DIRECTIONAL_REFINEMENT")
        endif()
        get_target_property(extra ${shaders}-refinement FILES)
        add_dependencies(${target} ${shaders}-refinement)
        list(APPEND files ${extra})
    endif()
    foreach(file IN LISTS files)
        get_property(recipe GLOBAL PROPERTY "ENGINE_GRID_${file}")
        if(recipe)
            set_property(TARGET ${target} APPEND PROPERTY ENGINE_GRID_CAMERAS "${file}")
        endif()
    endforeach()
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS ${files})
    if(EMSCRIPTEN)
        set_property(TARGET ${target} PROPERTY CXX_SCAN_FOR_MODULES OFF)
        # Copy into one folder and preload it once. A preload per file outgrew the Windows
        # command line once a host staged about fifty programs.
        get_target_property(folder ${target} ENGINE_SHADER_FOLDER)
        if(NOT folder)
            set(folder "${CMAKE_CURRENT_BINARY_DIR}/${target}-shaders")
            set_property(TARGET ${target} PROPERTY ENGINE_SHADER_FOLDER "${folder}")
            file(MAKE_DIRECTORY "${folder}")
            target_link_options(${target} PRIVATE "SHELL:--preload-file \"${folder}@/shaders\"")
            # Empty it before the copies below, so a program the host stops staging is neither
            # preloaded nor found by name.
            add_custom_command(TARGET ${target} PRE_LINK
                COMMAND "${CMAKE_COMMAND}" -E remove_directory "${folder}"
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${folder}"
                VERBATIM)
        endif()
        add_custom_command(TARGET ${target} PRE_LINK
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${files} "${folder}"
            VERBATIM)
    else()
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:${target}>/shaders"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different ${files} "$<TARGET_FILE_DIR:${target}>/shaders"
            VERBATIM)
    endif()
endfunction()

# Forward hosts get the HUD with the stock profile. Pipeline hosts that call
# Pipeline::setHud opt in here. Staging twice on one target is harmless.
function(engine_stage_hud target)
    get_target_property(staged ${target} ENGINE_STAGED_HUD)
    if(staged)
        return()
    endif()
    set_property(TARGET ${target} PROPERTY ENGINE_STAGED_HUD TRUE)
    engine_stage_shaders(${target} engine-hud-shaders)
endfunction()

function(engine_stage_forward target)
    engine_stage_shaders(${target} engine-forward-shaders)
    engine_stage_hud(${target})
endfunction()

function(engine_stage_pipeline target)
    engine_stage_shaders(${target} engine-pipeline-shaders)
endfunction()

function(engine_stage_atmosphere target)
    engine_stage_shaders(${target} engine-atmosphere-shaders ${ARGN})
endfunction()

function(engine_stage_photometric target)
    engine_stage_shaders(${target} engine-photometric-shaders ${ARGN})
endfunction()

# Call after staging photometric lighting, optional camera passes and materials.
# Each target compiles only the camera variants it actually stages.
function(engine_stage_diffuse_grid target)
    get_target_property(cameras ${target} ENGINE_GRID_CAMERAS)
    if(NOT cameras)
        message(FATAL_ERROR "Stage photometric lighting and materials before engine_stage_diffuse_grid(${target})")
    endif()
    list(REMOVE_DUPLICATES cameras)
    set(programs)
    foreach(file IN LISTS cameras)
        get_property(recipe GLOBAL PROPERTY "ENGINE_GRID_${file}")
        get_property(ENGINE_SHADER_DEPENDS GLOBAL PROPERTY "ENGINE_GRID_DEPS_${file}")
        engine_shader(variant "${CMAKE_CURRENT_BINARY_DIR}/${target}-grid" ${recipe} -DDIFFUSE_GRID=1)
        list(APPEND programs "${variant}")
    endforeach()
    add_custom_target(${target}-grid-cameras DEPENDS ${programs})
    set_property(TARGET ${target}-grid-cameras PROPERTY FILES "${programs}")
    engine_stage_shaders(${target} engine-grid-shaders)
    engine_stage_shaders(${target} ${target}-grid-cameras)
endfunction()

# Automatic exposure and HDR output. Pair with Quality::outputPass.
function(engine_stage_output target)
    engine_stage_shaders(${target} engine-output-shaders)
endfunction()

# Volumetric fog. Pair with Quality::fogTile and the photometric programs. See docs/fog.md.
function(engine_stage_fog target)
    if(EMSCRIPTEN)
        get_target_property(files engine-fog-shaders FILES)
        get_target_property(folder engine-fog-shaders ENGINE_FOLDER)
        add_dependencies(${target} engine-fog-shaders)
        set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS ${files})
        set_property(TARGET ${target} PROPERTY CXX_SCAN_FOR_MODULES OFF)
        target_link_options(${target} PRIVATE "SHELL:--preload-file \"${folder}@/shaders\"")
    else()
        engine_stage_shaders(${target} engine-fog-shaders)
    endif()
endfunction()

# Screen-space reflections. Pair with Quality::screenReflections and engine_stage_photometric.
# See docs/reflections.md.
function(engine_stage_reflections target)
    engine_stage_shaders(${target} engine-reflection-shaders)
    set_property(TARGET ${target} PROPERTY ENGINE_REFLECTIONS_STAGED TRUE)
    _engine_stage_reflected_indirect(${target})
endfunction()

# Finish::bloomFilter pyramid. Pair with Quality::bloomPyramid and engine_stage_output.
function(engine_stage_bloom target)
    engine_stage_shaders(${target} engine-bloom-shaders)
endfunction()

# Ambient occlusion. Pair with Quality::ambientOcclusion, and stage host surface shaders with
# engine_stage_material(... OCCLUSION). See docs/ambient-occlusion.md.
function(engine_stage_ambient_occlusion target)
    engine_stage_shaders(${target} engine-ambient-occlusion-shaders)
endfunction()

function(engine_stage_joint_filtering target)
    engine_stage_shaders(${target} engine-joint-filtering-shaders)
endfunction()

function(engine_stage_page_filters target)
    engine_stage_shaders(${target} engine-page-filter-shaders)
endfunction()

# Compile a host's surface shader for every pass that draws it. NAME goes into
# Quality::shaders. FILTERS lists the PageFilter programs to build, soft by default.
# SOURCE defines materialSurface and materialColor. VERTEX also compiles its
# materialVertex into the camera, sun map and shadow page vertex programs. OCCLUSION also builds
# the programs that Quality::ambientOcclusion draws with. See docs/shaders.md and
# docs/ambient-occlusion.md.
function(engine_stage_material target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "VERTEX;OCCLUSION" "NAME;SOURCE" "FILTERS")
    if(NOT arg_NAME MATCHES "^[a-z0-9_]+$" OR NOT arg_SOURCE OR arg_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "Use engine_stage_material(<target> NAME <a-z0-9_> SOURCE <file.slang> [VERTEX] [FILTERS soft compact hard] [OCCLUSION])")
    endif()
    if(arg_NAME STREQUAL "terrain_layers" AND NOT ENGINE_STAGING_TERRAIN_LAYERS)
        message(FATAL_ERROR "terrain_layers is the engine's terrain layer program. Stage it with "
                            "engine_stage_terrain_layers(${target}) or give your shader another NAME")
    endif()
    cmake_path(ABSOLUTE_PATH arg_SOURCE BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
    if(NOT EXISTS "${arg_SOURCE}")
        message(FATAL_ERROR "Missing host shader ${arg_SOURCE}")
    endif()
    if(NOT arg_FILTERS)
        set(arg_FILTERS soft)
    endif()
    get_target_property(shaders engine-device SOURCE_DIR)
    set(shaders "${shaders}/shaders")
    set(dir "${CMAKE_CURRENT_BINARY_DIR}/${target}-materials")
    set(include "${dir}/${arg_NAME}")
    file(CONFIGURE OUTPUT "${include}/host-material.slang" CONTENT "#include \"@arg_SOURCE@\"\n" @ONLY)
    cmake_path(GET arg_SOURCE PARENT_PATH folder)
    file(GLOB ENGINE_SHADER_DEPENDS CONFIGURE_DEPENDS "${folder}/*.slang")
    list(APPEND ENGINE_SHADER_DEPENDS "${include}/host-material.slang")
    set(options -DPHOTOMETRIC=1 -DMATERIAL=1 -I "${include}")
    set(pages -DSHADOW_PAGES=1 -DCENTER_PAGES=1)
    set(stem "material-${arg_NAME}")
    engine_shader(light "${dir}" ${stem}-light-ps "${shaders}/transport.slang" psLight fragment ${options})
    engine_shader(scene "${dir}" ${stem}-scene-ps "${shaders}/transport.slang" psScene fragment ${options})
    engine_shader(page "${dir}" ${stem}-page-ps "${shaders}/shadow-pages.slang" psPage fragment
                  -DPAGE_CAST=1 -DMATERIAL=1 -I "${include}")
    set(files "${light}" "${scene}" "${page}")
    engine_material_vertex(files "${target}" "${dir}" "${stem}" "${arg_SOURCE}" "${include}" ${arg_VERTEX})
    foreach(filter IN LISTS arg_FILTERS)
        if(filter STREQUAL "soft")
            engine_shader(ps "${dir}" ${stem}-center-pages-ps "${shaders}/transport.slang" psScene fragment
                          ${options} ${pages})
        elseif(filter STREQUAL "compact")
            engine_shader(ps "${dir}" ${stem}-compact-pages-ps "${shaders}/transport.slang" psScene fragment
                          ${options} ${pages} -DPAGE_FILTER=1)
        elseif(filter STREQUAL "hard")
            engine_shader(ps "${dir}" ${stem}-hard-pages-ps "${shaders}/transport.slang" psScene fragment
                          ${options} ${pages} -DPAGE_FILTER=2)
        else()
            message(FATAL_ERROR "Unknown page filter ${filter}. Use soft, compact or hard")
        endif()
        list(APPEND files "${ps}")
    endforeach()
    if(arg_OCCLUSION)
        engine_shader(scene "${dir}" ${stem}-occlusion-scene-ps "${shaders}/transport.slang" psScene fragment
                      ${options} -DOCCLUSION=1)
        engine_shader(center "${dir}" ${stem}-occlusion-center-pages-ps "${shaders}/transport.slang" psScene
                      fragment ${options} ${pages} -DOCCLUSION=1)
        list(APPEND files "${scene}" "${center}")
    endif()
    add_custom_target(${target}-${stem} DEPENDS ${files})
    set_property(TARGET ${target}-${stem} PROPERTY FILES "${files}")
    engine_stage_shaders(${target} ${target}-${stem})
endfunction()

# Transmission, sheen, specular, ior and glTF anisotropy. Pair with Quality::lobes.
function(engine_stage_lobes target)
    engine_stage_shaders(${target} engine-lobe-shaders)
endfunction()

# The engine's terrain layer program, Quality::shaders name terrain_layers, for
# Pipeline::setTerrainLayers. FILTERS as engine_stage_material. See docs/terrain.md.
function(engine_stage_terrain_layers target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "FILTERS")
    if(arg_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "Use engine_stage_terrain_layers(<target> [FILTERS soft compact hard])")
    endif()
    get_target_property(shaders engine-device SOURCE_DIR)
    set(ENGINE_STAGING_TERRAIN_LAYERS TRUE)
    if(arg_FILTERS)
        engine_stage_material(${target} NAME terrain_layers SOURCE "${shaders}/shaders/terrain-layers.slang"
                              FILTERS ${arg_FILTERS})
    else()
        engine_stage_material(${target} NAME terrain_layers SOURCE "${shaders}/shaders/terrain-layers.slang")
    endif()
endfunction()

# Vertex programs for a host shader that defines materialVertex. Without VERTEX, remove
# programs an earlier build staged beside a Windows player on every build, so the Pipeline
# does not use them.
function(engine_material_vertex list target dir stem source include vertex)
    get_target_property(shaders engine-device SOURCE_DIR)
    set(shaders "${shaders}/shaders")
    file(READ "${source}" text)
    set(defines FALSE)
    if(text MATCHES "void[ \t\r\n]+materialVertex[ \t\r\n]*\\(")
        set(defines TRUE)
    endif()
    if(NOT vertex)
        if(defines)
            message(WARNING "${source} defines materialVertex. Add VERTEX to engine_stage_material to run it")
        endif()
        if(NOT EMSCRIPTEN)
            add_custom_target(${target}-${stem}-no-vertex ALL COMMAND "${CMAKE_COMMAND}" -E rm -f
                "$<TARGET_FILE_DIR:${target}>/shaders/${stem}-scene-vs.dxil"
                "$<TARGET_FILE_DIR:${target}>/shaders/${stem}-light-vs.dxil"
                "$<TARGET_FILE_DIR:${target}>/shaders/${stem}-page-vs.dxil" VERBATIM)
        endif()
        return()
    endif()
    if(NOT defines)
        message(FATAL_ERROR "${source} has no materialVertex function. Define void materialVertex("
                            "MaterialVertexInput i, inout MaterialVertex v) or remove VERTEX")
    endif()
    set(options -DPHOTOMETRIC=1 -DMATERIAL=1 -DMATERIAL_VERTEX=1 -I "${include}")
    set(camera ${options})
    if(NOT EMSCRIPTEN)
        list(APPEND camera -DPRECISE_CAMERA=1) # Matches physical-scene-vs.
    endif()
    engine_shader(scene "${dir}" ${stem}-scene-vs "${shaders}/transport.slang" vsScene vertex ${camera})
    engine_shader(light "${dir}" ${stem}-light-vs "${shaders}/transport.slang" vsLight vertex ${options})
    engine_shader(page "${dir}" ${stem}-page-vs "${shaders}/shadow-pages.slang" vsPage vertex
                  -DPAGE_CAST=1 -DMATERIAL=1 -DMATERIAL_VERTEX=1 -I "${include}")
    set(${list} ${${list}} "${scene}" "${light}" "${page}" PARENT_SCOPE)
endfunction()

function(engine_stage_differential_motion target)
    engine_stage_shaders(${target} engine-differential-motion-shaders)
endfunction()

function(engine_stage_photometric_cutouts target)
    engine_stage_shaders(${target} engine-physical-cutout-shaders ${ARGN})
endfunction()

function(engine_stage_atmosphere_cutouts target)
    engine_stage_shaders(${target} engine-atmosphere-cutout-shaders ${ARGN})
endfunction()

function(engine_stage_bend target)
    engine_stage_shaders(${target} engine-bend-shaders)
endfunction()

function(engine_stage_skinning target)
    engine_stage_shaders(${target} engine-skinning-shaders)
endfunction()

function(engine_stage_culling target)
    engine_stage_shaders(${target} engine-culling-shaders)
endfunction()
