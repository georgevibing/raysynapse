cmake_minimum_required(VERSION 3.28)
project(KitCheck LANGUAGES CXX)
set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RaySynapse checkout")
option(KIT_CHECK_UPSCALING_REFERENCE "Build only the isolated Windows FSR reference host" OFF)
if(KIT_CHECK_UPSCALING_REFERENCE)
    add_subdirectory(upscaling)
    return()
endif()
set(ENGINE_BUILD_DEVICE ON)
set(ENGINE_BUILD_TEXT ON)
set(ENGINE_BUILD_INPUT ON)
set(ENGINE_BUILD_SAVE ON)
set(ENGINE_BUILD_ASSETS ON)    # With animation: the stage, for the terrain check on a Stage.
set(ENGINE_BUILD_ANIMATION ON)
set(BUILD_TESTING OFF)
option(KIT_CHECK_RECORD_INPUTS "Record the opaque --temporal chart's resolve inputs for offline replay" OFF)
option(KIT_CHECK_THIN_GEOMETRY "Supply local wire widths and two-axis lamp footprints in --temporal" OFF)
option(KIT_CHECK_RECORD_IDENTITIES "Record a separate draw ID pass for --temporal thin inputs" OFF)
option(KIT_CHECK_RECORD_FOREGROUND "Record scaled --temporal runs with the separate thin foreground and surface history" OFF)
if((KIT_CHECK_RECORD_IDENTITIES OR KIT_CHECK_RECORD_FOREGROUND) AND NOT (KIT_CHECK_RECORD_INPUTS AND KIT_CHECK_THIN_GEOMETRY))
    message(FATAL_ERROR "Record identities or foreground with KIT_CHECK_RECORD_INPUTS and KIT_CHECK_THIN_GEOMETRY")
endif()
set(kitEngine "${RAYSYNAPSE_ROOT}/engine")
if(KIT_CHECK_RECORD_INPUTS)
    if(KIT_CHECK_TEMPORAL_CEILING OR KIT_CHECK_FSR2 OR KIT_CHECK_OUTPUT_HISTORY)
        message(FATAL_ERROR "Record the automatic temporal chart in a separate build without comparison options")
    endif()
    include(record/fixture.cmake)
endif()
add_subdirectory("${kitEngine}" renderer)
# MSVC refuses members that are named out of order, `{.b = 1, .a = 2}`. So does this folder with Clang, which only warns.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_compile_options(-Werror=reorder-init-list)
endif()
option(KIT_CHECK_SKY "Give the programs of kit-check the open sky and weather, for compile.mjs and --receiver" OFF)
option(KIT_CHECK_COST "Add kit-check --cost, which times materialVertex with D3D12 timestamps" OFF)
option(KIT_CHECK_OUTPUT_HISTORY "Force output-sized history in kit-check --temporal" OFF)
option(KIT_CHECK_TEMPORAL_EFFECTS "Exercise 67% temporal views in --exposure and --options" OFF)
option(KIT_CHECK_TEMPORAL_CEILING "Capture the spatial reference for kit-check --temporal on Windows" OFF)
set(KIT_CHECK_CEILING_GRID "8" CACHE STRING "Spatial samples along each axis for KIT_CHECK_TEMPORAL_CEILING (8 or 16)")
option(KIT_CHECK_FSR2 "Measure AMD FSR 2.2.1 using kit-check --temporal on Windows D3D12" OFF)
if(KIT_CHECK_COST AND NOT EMSCRIPTEN)
    target_compile_definitions(engine-device PUBLIC ENGINE_STUDIO_BENCHMARK=1)
endif()

set(folder "${CMAKE_CURRENT_BINARY_DIR}/player")
set(starter "${CMAKE_CURRENT_SOURCE_DIR}/../starter/template")
add_executable(kit-check main.cpp)
if(RAYSYNAPSE_EXPERIMENTAL_PANEL_GI)
    target_compile_definitions(kit-check PRIVATE KIT_CHECK_PANEL_GI=1)
endif()
if(KIT_CHECK_THIN_GEOMETRY)
    if(KIT_CHECK_TEMPORAL_CEILING OR KIT_CHECK_FSR2)
        message(FATAL_ERROR "Keep reference captures separate from the thin-geometry trial")
    endif()
    target_compile_definitions(kit-check PRIVATE KIT_CHECK_THIN_GEOMETRY=1)
endif()
if(KIT_CHECK_RECORD_INPUTS)
    target_compile_definitions(kit-check PRIVATE KIT_CHECK_RECORD_INPUTS=1)
    if(KIT_CHECK_RECORD_IDENTITIES)
        target_compile_definitions(kit-check PRIVATE KIT_CHECK_RECORD_IDENTITIES=1)
    endif()
    if(KIT_CHECK_RECORD_FOREGROUND)
        target_compile_definitions(kit-check PRIVATE KIT_CHECK_RECORD_FOREGROUND=1)
    endif()
    target_include_directories(engine-device PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/record")
endif()
if(KIT_CHECK_TEMPORAL_CEILING)
    if(NOT WIN32 OR KIT_CHECK_FSR2 OR KIT_CHECK_OUTPUT_HISTORY)
        message(FATAL_ERROR "Use a separate Windows build for KIT_CHECK_TEMPORAL_CEILING without FSR or forced history")
    endif()
    if(NOT KIT_CHECK_CEILING_GRID MATCHES "^(8|16)$")
        message(FATAL_ERROR "Choose KIT_CHECK_CEILING_GRID=8 (64 samples) or 16 (256 samples)")
    endif()
    target_compile_definitions(kit-check PRIVATE KIT_CHECK_TEMPORAL_CEILING=${KIT_CHECK_CEILING_GRID})
endif()
if(KIT_CHECK_TEMPORAL_EFFECTS)
    target_compile_definitions(kit-check PRIVATE KIT_CHECK_TEMPORAL_EFFECTS=1)
endif()
if(KIT_CHECK_OUTPUT_HISTORY OR KIT_CHECK_FSR2)
    target_compile_definitions(kit-check PRIVATE KIT_CHECK_OUTPUT_HISTORY=1)
endif()
if(KIT_CHECK_FSR2)
    include(fsr.cmake)
    kit_check_fsr()
    target_compile_definitions(kit-check PRIVATE KIT_CHECK_FSR2=1)
endif()
set_target_properties(kit-check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${folder}")
target_link_libraries(kit-check PRIVATE engine::device engine::text engine::stage engine::assets-stream engine::input engine::save)
engine_stage_forward(kit-check)
engine_stage_pipeline(kit-check)
engine_stage_photometric(kit-check DIRECTIONAL_REFINEMENT)
engine_stage_photometric_cutouts(kit-check)
engine_stage_differential_motion(kit-check)
engine_stage_joint_filtering(kit-check)
engine_stage_indirect_light(kit-check)
engine_stage_output(kit-check)
engine_stage_fog(kit-check) # The fog check.
engine_stage_volumes(kit-check) # The option pairs.
engine_stage_bloom(kit-check) # kit-check --bloom: the bloom pyramid.
engine_stage_focus(kit-check) # kit-check --focus: the layered focus blur.
engine_stage_outlines(kit-check) # kit-check --marks: outlines around chosen draws.
engine_stage_reflections(kit-check) # kit-check --reflections: screen-space reflections.
engine_stage_ambient_occlusion(kit-check) # The occlusion check.
engine_stage_contact_shadows(kit-check) # kit-check --dense-contact.
engine_stage_ray_shadows(kit-check) # kit-check --dense-rays.
engine_stage_bend(kit-check) # The occlusion check bends a stalk with Quality::computeBend.
engine_stage_atmosphere(kit-check) # The exposure check's atmosphere steps.
engine_stage_lobes(kit-check) # The material lobe check (--lobes).
engine_stage_scatter(kit-check)
engine_stage_page_filters(kit-check) # kit-check --receiver: compact and hard page filters.
engine_stage_material(kit-check NAME toon SOURCE "${starter}/shaders/toon.slang" OCCLUSION)
engine_stage_material(kit-check NAME dissolve SOURCE "${starter}/shaders/dissolve.slang")
engine_stage_material(kit-check NAME wave SOURCE wave.slang VERTEX OCCLUSION)
engine_stage_material(kit-check NAME sway SOURCE sway.slang VERTEX OCCLUSION) # The grove of kit-check --dense-scene.
engine_stage_material(kit-check NAME cut SOURCE cut.slang)
engine_stage_material(kit-check NAME cut_discard SOURCE cut-discard.slang)
engine_stage_material(kit-check NAME strands SOURCE strands.slang)
engine_stage_terrain_layers(kit-check) # The terrain check's textured layers.
engine_stage_skinning(kit-check) # The vertex check poses a bar on the GPU.
if(KIT_CHECK_COST AND NOT EMSCRIPTEN)
    engine_stage_material(kit-check NAME still SOURCE still.slang)
endif()
engine_stage_sky(kit-check) # kit-check --sky.
engine_stage_material(kit-check NAME plain SOURCE plain.slang OCCLUSION)
engine_stage_material(kit-check NAME painted SOURCE painted.slang OCCLUSION) # kit-check --painted.
engine_stage_material(kit-check NAME behind SOURCE behind.slang VERTEX OCCLUSION) # kit-check --behind.
engine_stage_material(kit-check NAME kept SOURCE kept.slang OCCLUSION LOBES) # kit-check --kept.
engine_stage_material(kit-check NAME kept_behind SOURCE kept-behind.slang VERTEX OCCLUSION LOBES)
if(KIT_CHECK_SKY)
    engine_stage_open_sky(kit-check)
    engine_stage_weather(kit-check)
    target_compile_definitions(kit-check PRIVATE KIT_CHECK_SKY=1) # Two more setups of --receiver.
    set(own "${RAYSYNAPSE_ROOT}/packages/raysynapse/test-shaders") # Two more that keep their lobes, as a game writes them.
    engine_stage_material(kit-check NAME frost SOURCE "${own}/frost.slang" LOBES)
    engine_stage_material(kit-check NAME wall SOURCE "${own}/wall.slang" VERTEX LOBES)
endif()
engine_stage_diffuse_grid(kit-check)
engine_stage_baked_light(kit-check) # kit-check --baked.
if(MSVC)
    target_compile_options(kit-check PRIVATE /W4 /utf-8 /bigobj)
endif()
# The lobe check's GPU skinning steps pose the starter robot (requires pnpm install).
find_program(KIT_CHECK_NODE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(robot "${CMAKE_CURRENT_BINARY_DIR}/robot.rig")
add_custom_command(OUTPUT "${robot}"
    COMMAND "${KIT_CHECK_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/robot-uv.mjs" "${starter}/models/robot.glb" "${robot}.glb"
    COMMAND "${KIT_CHECK_NODE}" "${RAYSYNAPSE_ROOT}/engine/animation/model.mjs" "${robot}.glb" "${robot}"
    DEPENDS "${starter}/models/robot.glb" "${CMAKE_CURRENT_SOURCE_DIR}/robot-uv.mjs" "${RAYSYNAPSE_ROOT}/engine/animation/model.mjs"
            "${RAYSYNAPSE_ROOT}/engine/animation/pack.mjs" "${RAYSYNAPSE_ROOT}/engine/animation/gltf.mjs"
            "${RAYSYNAPSE_ROOT}/engine/assets/pack.mjs"
    COMMENT "Packing the starter robot for kit-check --lobes"
    VERBATIM)
add_custom_target(kit-check-robot DEPENDS "${robot}")
add_dependencies(kit-check kit-check-robot)
set_property(TARGET kit-check APPEND PROPERTY LINK_DEPENDS "${robot}") # Either player takes it along when it links.
set(clusters "${CMAKE_CURRENT_BINARY_DIR}/clusters") # The models of kit-check --clusters and --dense-light.
set(cluster_pages "${CMAKE_CURRENT_BINARY_DIR}/cluster-pages") # What three of them read while they draw.
add_custom_command(OUTPUT "${clusters}/ring.pack" "${clusters}/crown.pack" "${clusters}/plate.pack"
        "${clusters}/board.pack" "${clusters}/ring-s.pack" "${clusters}/crown-s.pack" "${clusters}/board-s.pack"
        "${clusters}/slab.pack" "${clusters}/knob.pack" "${clusters}/tile.pack"
        "${cluster_pages}/ring.pages" "${cluster_pages}/crown.pages" "${cluster_pages}/board.pages"
    COMMAND "${KIT_CHECK_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/cluster-models.mjs" "${clusters}" "${cluster_pages}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/cluster-models.mjs" "${CMAKE_CURRENT_SOURCE_DIR}/reference/mesh.mjs"
            "${RAYSYNAPSE_ROOT}/engine/animation/model.mjs" "${RAYSYNAPSE_ROOT}/engine/assets/geometry.mjs"
            "${RAYSYNAPSE_ROOT}/engine/assets/clusters.mjs" "${RAYSYNAPSE_ROOT}/engine/assets/cluster-pack.mjs"
            "${RAYSYNAPSE_ROOT}/engine/assets/cluster-skin.mjs"
            "${RAYSYNAPSE_ROOT}/engine/assets/mips.mjs" "${RAYSYNAPSE_ROOT}/engine/assets/pack.mjs"
    COMMENT "Making the models of kit-check --clusters and --dense-light"
    VERBATIM)
add_custom_target(kit-check-clusters DEPENDS "${clusters}/ring.pack")
add_dependencies(kit-check kit-check-clusters)
set_property(TARGET kit-check APPEND PROPERTY LINK_DEPENDS "${clusters}/ring.pack")
if(EMSCRIPTEN)
    target_link_options(kit-check PRIVATE "SHELL:--preload-file \"${clusters}@/clusters\"")
    target_link_options(kit-check PRIVATE -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576 -sENVIRONMENT=web
        -sNO_EXIT_RUNTIME=1 -sMODULARIZE=1 -sEXPORT_ES6=1 --no-entry -sEXPORTED_RUNTIME_METHODS=UTF8ToString
        "SHELL:--preload-file \"${starter}/fonts@/fonts\"" "SHELL:--preload-file \"${robot}@/robot.rig\"")
    configure_file(index.html "${folder}/index.html" COPYONLY)
    configure_file(lamps.js "${folder}/lamps.js" COPYONLY) # index.html?lamps=cost.
else()
    add_custom_command(TARGET kit-check POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
        "${starter}/fonts" "${folder}/fonts" VERBATIM)
    add_custom_command(TARGET kit-check POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${robot}" "${folder}/robot.rig" VERBATIM)
    add_custom_command(TARGET kit-check POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
        "${clusters}" "${folder}/clusters" VERBATIM)
endif()
add_custom_command(TARGET kit-check POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
    "${cluster_pages}" "${folder}/cluster-pages" VERBATIM)

# Some pairs of --behind and --kept for a Windows computer without a graphics card: kit-check-host-shaders
# (host-shaders.cpp), with no more programs than they need. CI builds it alone.
if(WIN32 AND NOT KIT_CHECK_RECORD_INPUTS AND NOT KIT_CHECK_TEMPORAL_CEILING AND NOT KIT_CHECK_FSR2)
    add_executable(kit-check-host-shaders EXCLUDE_FROM_ALL host-shaders.cpp)
    set_target_properties(kit-check-host-shaders PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/host-shaders-player")
    target_link_libraries(kit-check-host-shaders PRIVATE engine::device engine::stage)
    engine_stage_pipeline(kit-check-host-shaders)
    engine_stage_hud(kit-check-host-shaders) # Shows a render target.
    engine_stage_photometric(kit-check-host-shaders)
    engine_stage_lobes(kit-check-host-shaders)
    engine_stage_material(kit-check-host-shaders NAME plain SOURCE plain.slang)
    engine_stage_material(kit-check-host-shaders NAME behind SOURCE behind.slang VERTEX)
    engine_stage_material(kit-check-host-shaders NAME kept SOURCE kept.slang LOBES)
    engine_stage_material(kit-check-host-shaders NAME kept_behind SOURCE kept-behind.slang VERTEX LOBES)
    if(MSVC)
        target_compile_options(kit-check-host-shaders PRIVATE /W4 /utf-8)
    endif()
endif()

# Posed bodies from clusters: kit-check-bodies (bodies.cpp), a small player of its own.
if(NOT KIT_CHECK_RECORD_INPUTS AND NOT KIT_CHECK_TEMPORAL_CEILING AND NOT KIT_CHECK_FSR2)
    set(bodyFolder "${CMAKE_CURRENT_BINARY_DIR}/bodies-player")
    set(bodyModels "${CMAKE_CURRENT_BINARY_DIR}/bodies")
    add_executable(kit-check-bodies bodies.cpp)
    set_target_properties(kit-check-bodies PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${bodyFolder}")
    target_link_libraries(kit-check-bodies PRIVATE engine::device engine::stage engine::assets-stream)
    engine_stage_forward(kit-check-bodies)
    engine_stage_pipeline(kit-check-bodies)
    engine_stage_photometric(kit-check-bodies)
    engine_stage_photometric_cutouts(kit-check-bodies)
    engine_stage_output(kit-check-bodies)
    engine_stage_skinning(kit-check-bodies)
    engine_stage_reflections(kit-check-bodies)
    engine_stage_ray_shadows(kit-check-bodies)
    engine_stage_contact_shadows(kit-check-bodies)
    engine_stage_outlines(kit-check-bodies)
    engine_stage_lobes(kit-check-bodies)
    engine_stage_material(kit-check-bodies NAME plain SOURCE plain.slang)
    engine_stage_material(kit-check-bodies NAME kept SOURCE kept.slang OCCLUSION LOBES)
    engine_stage_material(kit-check-bodies NAME kept_seen SOURCE kept-seen.slang)
    engine_stage_material(kit-check-bodies NAME kept_behind SOURCE kept-behind.slang VERTEX OCCLUSION LOBES)
    engine_stage_baked_light(kit-check-bodies)
    engine_stage_diffuse_grid(kit-check-bodies)
    if(MSVC)
        target_compile_options(kit-check-bodies PRIVATE /W4 /utf-8)
    endif()
    add_custom_command(OUTPUT "${bodyModels}/trunk.rig" "${bodyModels}/star.rig" "${bodyModels}/stalk.rig" "${bodyModels}/plate.pack" "${bodyModels}/stump.pack"
            "${bodyModels}/trunk-s.rig" "${bodyModels}/stump-s.pack"
        COMMAND "${KIT_CHECK_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/body-models.mjs" "${bodyModels}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/body-models.mjs" "${CMAKE_CURRENT_SOURCE_DIR}/reference/mesh.mjs"
                "${RAYSYNAPSE_ROOT}/engine/animation/model.mjs" "${RAYSYNAPSE_ROOT}/engine/animation/gltf.mjs"
                "${RAYSYNAPSE_ROOT}/engine/animation/pack.mjs" "${RAYSYNAPSE_ROOT}/engine/assets/geometry.mjs"
                "${RAYSYNAPSE_ROOT}/engine/assets/clusters.mjs" "${RAYSYNAPSE_ROOT}/engine/assets/cluster-pack.mjs"
                "${RAYSYNAPSE_ROOT}/engine/assets/cluster-skin.mjs" "${RAYSYNAPSE_ROOT}/engine/assets/skinned.mjs"
                "${RAYSYNAPSE_ROOT}/engine/assets/mips.mjs" "${RAYSYNAPSE_ROOT}/engine/assets/pack.mjs"
        COMMENT "Making the models of kit-check-bodies"
        VERBATIM)
    add_custom_target(kit-check-body-models DEPENDS "${bodyModels}/trunk.rig")
    add_dependencies(kit-check-bodies kit-check-body-models)
    set_property(TARGET kit-check-bodies APPEND PROPERTY LINK_DEPENDS "${bodyModels}/trunk.rig")
    if(EMSCRIPTEN)
        target_link_options(kit-check-bodies PRIVATE "SHELL:--preload-file \"${bodyModels}@/bodies\"" -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576 -sENVIRONMENT=web
            -sNO_EXIT_RUNTIME=1 -sMODULARIZE=1 -sEXPORT_ES6=1 --no-entry -sFORCE_FILESYSTEM=1 "-sEXPORTED_RUNTIME_METHODS=UTF8ToString,FS_createDataFile")
        configure_file(bodies.html "${bodyFolder}/index.html" COPYONLY)
    else()
        add_custom_command(TARGET kit-check-bodies POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
            "${bodyModels}" "${bodyFolder}/bodies" VERBATIM)
    endif()
    if(NOT EMSCRIPTEN) # Memory that the graphics card refuses for one frame: kit-check-refusals (refusals.cpp).
        set(refusalFolder "${CMAKE_CURRENT_BINARY_DIR}/refusals-player")
        add_executable(kit-check-refusals refusals.cpp)
        set_target_properties(kit-check-refusals PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${refusalFolder}")
        target_link_libraries(kit-check-refusals PRIVATE engine::device engine::stage d3d12 dxgi)
        if(ENGINE_UPSCALE_TESTING)
            target_sources(kit-check-refusals PRIVATE vendor-refusals.cpp)
            target_compile_definitions(kit-check-refusals PRIVATE ENGINE_UPSCALE_TESTING=1
                $<$<BOOL:${ENGINE_ENABLE_STREAMLINE}>:ENGINE_ENABLE_STREAMLINE=1>
                $<$<BOOL:${ENGINE_ENABLE_FSR_SIGNED}>:ENGINE_ENABLE_FSR_SIGNED=1>)
            target_link_libraries(kit-check-refusals PRIVATE d3dcompiler user32 bcrypt windowscodecs ole32)
        endif()
        if(COMMAND engine_stage_upscale_notices)
            engine_stage_upscale_notices(kit-check-refusals)
        endif()
        engine_stage_forward(kit-check-refusals)
        engine_stage_pipeline(kit-check-refusals)
        engine_stage_hud(kit-check-refusals)
        engine_stage_photometric(kit-check-refusals)
        engine_stage_output(kit-check-refusals)
        engine_stage_upscaling(kit-check-refusals)
        engine_stage_skinning(kit-check-refusals)
        engine_stage_reflections(kit-check-refusals)
        engine_stage_ray_shadows(kit-check-refusals)
        engine_stage_contact_shadows(kit-check-refusals)
        engine_stage_ambient_occlusion(kit-check-refusals)
        engine_stage_outlines(kit-check-refusals)
        engine_stage_fog(kit-check-refusals)
        engine_stage_volumes(kit-check-refusals)
        engine_stage_open_sky(kit-check-refusals)
        engine_stage_weather(kit-check-refusals)
        engine_stage_bloom(kit-check-refusals)
        engine_stage_focus(kit-check-refusals)
        engine_stage_material(kit-check-refusals NAME painted SOURCE painted.slang OCCLUSION)
        engine_stage_diffuse_grid(kit-check-refusals)
        if(MSVC)
            target_compile_options(kit-check-refusals PRIVATE /W4 /utf-8 /bigobj)
        endif()
        add_dependencies(kit-check-refusals kit-check-body-models)
        add_custom_command(TARGET kit-check-refusals POST_BUILD COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
            "${bodyModels}" "${refusalFolder}/bodies" VERBATIM)
        # Small software-card fallback check for Windows CI: real compiled vendor
        # adapters, minimal shaders, zero body-model build cost.
        set(fallbackFolder "${CMAKE_CURRENT_BINARY_DIR}/upscale-fallbacks-player")
        add_executable(kit-check-upscale-fallbacks EXCLUDE_FROM_ALL upscale-fallbacks.cpp)
        set_target_properties(kit-check-upscale-fallbacks PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${fallbackFolder}")
        target_link_libraries(kit-check-upscale-fallbacks PRIVATE engine::device engine::stage d3d12 dxgi user32 bcrypt windowscodecs ole32)
        target_compile_definitions(kit-check-upscale-fallbacks PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE
            $<$<BOOL:${ENGINE_UPSCALE_TESTING}>:ENGINE_UPSCALE_TESTING=1>
            $<$<BOOL:${ENGINE_ENABLE_STREAMLINE}>:ENGINE_ENABLE_STREAMLINE=1>
            $<$<BOOL:${ENGINE_ENABLE_FSR_SIGNED}>:ENGINE_ENABLE_FSR_SIGNED=1>)
        engine_stage_pipeline(kit-check-upscale-fallbacks)
        engine_stage_photometric(kit-check-upscale-fallbacks)
        engine_stage_output(kit-check-upscale-fallbacks)
        engine_stage_upscaling(kit-check-upscale-fallbacks)
        if(COMMAND engine_stage_upscale_notices)
            engine_stage_upscale_notices(kit-check-upscale-fallbacks)
        endif()
        if(MSVC)
            target_compile_options(kit-check-upscale-fallbacks PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /EHsc)
        endif()
        # Link both the vendor bridge and its built-in fallback. The full
        # starter scene and effect shaders are staged by dlss-pc.mjs.
        add_executable(kit-check-dlss-pc EXCLUDE_FROM_ALL upscaling/dlss-pc.cpp)
        set_target_properties(kit-check-dlss-pc PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/dlss-pc-player")
        target_include_directories(kit-check-dlss-pc PRIVATE "${starter}" "${CMAKE_CURRENT_SOURCE_DIR}/upscaling")
        target_link_libraries(kit-check-dlss-pc PRIVATE engine::device engine::stage d3d12 dxgi user32 windowscodecs ole32)
        engine_stage_upscaling(kit-check-dlss-pc)
        target_compile_definitions(kit-check-dlss-pc PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE
            $<$<BOOL:${ENGINE_ENABLE_STREAMLINE}>:ENGINE_ENABLE_STREAMLINE=1>)
        if(ENGINE_ENABLE_STREAMLINE AND TARGET engine-upscale)
            get_target_property(_kit_dlss_sl_inc engine-upscale INCLUDE_DIRECTORIES)
            if(_kit_dlss_sl_inc)
                target_include_directories(kit-check-dlss-pc SYSTEM PRIVATE ${_kit_dlss_sl_inc})
            endif()
        endif()
        if(COMMAND engine_stage_upscale_notices)
            engine_stage_upscale_notices(kit-check-dlss-pc)
        endif()
        if(MSVC)
            target_compile_options(kit-check-dlss-pc PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /EHsc /bigobj)
            target_link_options(kit-check-dlss-pc PRIVATE /SUBSYSTEM:CONSOLE /ENTRY:wmainCRTStartup)
        endif()
    endif()
endif()

# The open sky beside every other feature: kit-check-open-sky (open-sky.cpp), a small player of its own.
if(NOT KIT_CHECK_RECORD_INPUTS AND NOT KIT_CHECK_TEMPORAL_CEILING AND NOT KIT_CHECK_FSR2)
    set(skyFolder "${CMAKE_CURRENT_BINARY_DIR}/open-sky-player")
    add_executable(kit-check-open-sky open-sky.cpp)
    if(WIN32)
        target_sources(kit-check-open-sky PRIVATE faults.cpp)
    endif()
    set_target_properties(kit-check-open-sky PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${skyFolder}")
    target_link_libraries(kit-check-open-sky PRIVATE engine::device engine::stage)
    engine_stage_forward(kit-check-open-sky)
    engine_stage_pipeline(kit-check-open-sky)
    engine_stage_photometric(kit-check-open-sky)
    engine_stage_photometric_cutouts(kit-check-open-sky)
    engine_stage_differential_motion(kit-check-open-sky)
    engine_stage_joint_filtering(kit-check-open-sky)
    engine_stage_indirect_light(kit-check-open-sky)
    engine_stage_output(kit-check-open-sky)
    engine_stage_bloom(kit-check-open-sky)
    if(COMMAND engine_stage_open_sky)
        engine_stage_open_sky(kit-check-open-sky)
        engine_stage_weather(kit-check-open-sky)
    endif()
    engine_stage_fog(kit-check-open-sky)
    engine_stage_volumes(kit-check-open-sky)
    engine_stage_reflections(kit-check-open-sky)
    engine_stage_ambient_occlusion(kit-check-open-sky)
    engine_stage_contact_shadows(kit-check-open-sky)
    engine_stage_ray_shadows(kit-check-open-sky)
    engine_stage_lobes(kit-check-open-sky)
    engine_stage_diffuse_grid(kit-check-open-sky)
    engine_stage_material(kit-check-open-sky NAME behind SOURCE behind.slang VERTEX OCCLUSION)
    if(MSVC)
        target_compile_options(kit-check-open-sky PRIVATE /W4 /utf-8)
    endif()
    add_dependencies(kit-check-open-sky kit-check-clusters)
    set_property(TARGET kit-check-open-sky APPEND PROPERTY LINK_DEPENDS "${clusters}/knob.pack")
    if(NOT EMSCRIPTEN)
        add_custom_command(TARGET kit-check-open-sky POST_BUILD COMMAND "${CMAKE_COMMAND}" -E make_directory "${skyFolder}/models"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${clusters}/knob.pack" "${skyFolder}/models/knob.pack" VERBATIM)
    else()
        target_link_options(kit-check-open-sky PRIVATE "SHELL:--preload-file \"${clusters}/knob.pack@/models/knob.pack\"")
        target_link_options(kit-check-open-sky PRIVATE -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576 -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1 -sMODULARIZE=1
            -sEXPORT_ES6=1 --no-entry "-sEXPORTED_RUNTIME_METHODS=UTF8ToString,ccall")
        configure_file(open-sky.html "${skyFolder}/index.html" COPYONLY)
    endif()
endif()

# Rain, snow and wet ground in a street: kit-check-weather (weather.cpp), a small player of its own.
if(COMMAND engine_stage_weather AND NOT KIT_CHECK_RECORD_INPUTS AND NOT KIT_CHECK_TEMPORAL_CEILING AND NOT KIT_CHECK_FSR2)
    set(weatherFolder "${CMAKE_CURRENT_BINARY_DIR}/weather-player")
    add_executable(kit-check-weather weather.cpp)
    set_target_properties(kit-check-weather PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${weatherFolder}")
    target_link_libraries(kit-check-weather PRIVATE engine::device engine::stage)
    engine_stage_forward(kit-check-weather)
    engine_stage_pipeline(kit-check-weather)
    engine_stage_photometric(kit-check-weather)
    engine_stage_output(kit-check-weather)
    engine_stage_bloom(kit-check-weather)
    engine_stage_open_sky(kit-check-weather)
    engine_stage_weather(kit-check-weather)
    engine_stage_fog(kit-check-weather)
    engine_stage_reflections(kit-check-weather)
    engine_stage_ambient_occlusion(kit-check-weather)
    engine_stage_lobes(kit-check-weather)
    engine_stage_material(kit-check-weather NAME plain SOURCE plain.slang OCCLUSION)
    if(MSVC)
        target_compile_options(kit-check-weather PRIVATE /W4 /utf-8)
    endif()
    if(EMSCRIPTEN)
        target_link_options(kit-check-weather PRIVATE -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576 -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1 -sMODULARIZE=1
            -sEXPORT_ES6=1 --no-entry "-sEXPORTED_RUNTIME_METHODS=UTF8ToString,ccall")
        configure_file(weather.html "${weatherFolder}/index.html" COPYONLY)
    endif()
endif()

# Techniques that no browser has: kit-check-techniques (techniques.cpp), a page of its own.
if(EMSCRIPTEN AND NOT KIT_CHECK_RECORD_INPUTS)
    set(techniqueFolder "${CMAKE_CURRENT_BINARY_DIR}/techniques-player")
    add_executable(kit-check-techniques techniques.cpp)
    set_target_properties(kit-check-techniques PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${techniqueFolder}")
    target_link_libraries(kit-check-techniques PRIVATE engine::device engine::stage)
    engine_stage_pipeline(kit-check-techniques)
    engine_stage_photometric(kit-check-techniques)
    engine_stage_output(kit-check-techniques)
    engine_stage_ray_shadows(kit-check-techniques)
    engine_stage_upscaling(kit-check-techniques)
    target_link_options(kit-check-techniques PRIVATE -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576 -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1 -sMODULARIZE=1
        -sEXPORT_ES6=1 --no-entry -sEXPORTED_RUNTIME_METHODS=UTF8ToString)
    configure_file(techniques.html "${techniqueFolder}/index.html" COPYONLY)
endif()
