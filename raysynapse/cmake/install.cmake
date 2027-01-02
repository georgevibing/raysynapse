include(CMakePackageConfigHelpers)

set(RAYSYNAPSE_PACKAGE_VERSION "0.1.0-alpha.14" CACHE STRING "C++ SDK version, the version of the release it ships in")
if(NOT RAYSYNAPSE_PACKAGE_VERSION MATCHES "^([0-9]+[.][0-9]+[.][0-9]+)(-[0-9A-Za-z.-]+)?$")
    message(FATAL_ERROR "Use a numeric SDK version with an optional prerelease suffix")
endif()
set(_rs_version "${CMAKE_MATCH_1}")
if(RAYSYNAPSE_ENABLE_STREAMLINE)
    message(FATAL_ERROR "The C++ package excludes the local Streamline SDK. Disable RAYSYNAPSE_ENABLE_STREAMLINE.")
endif()
if(RAYSYNAPSE_ENABLE_FSR_SIGNED)
    message(FATAL_ERROR "The C++ package excludes optional AMD signed upscaling headers. Disable RAYSYNAPSE_ENABLE_FSR_SIGNED.")
endif()
if(RAYSYNAPSE_UPSCALE_TESTING)
    message(FATAL_ERROR "The C++ package excludes diagnostic upscaler hooks. Disable RAYSYNAPSE_UPSCALE_TESTING.")
endif()
set(_rs_config "${CMAKE_INSTALL_LIBDIR}/cmake/RaySynapse")
set(_rs_data "${CMAKE_INSTALL_DATADIR}/raysynapse")
set(_rs_headers "${CMAKE_INSTALL_INCLUDEDIR}/raysynapse")
target_include_directories(raysynapse-render INTERFACE "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")

# Install only modules built in this configuration, including their header-only dependencies.
set(_rs_dirs render world)
foreach(module IN ITEMS assets animation stage materials editor text sound input save navigation physics device)
    if(TARGET raysynapse-${module})
        list(APPEND _rs_dirs "${module}")
    endif()
endforeach()
install(DIRECTORY ${_rs_dirs} DESTINATION "${_rs_headers}"
        FILES_MATCHING PATTERN "*.hpp" PATTERN "*.inl" PATTERN "*.def" REGEX "sound/(web|third-party)$|(input|save)/web$|navigation/recast$" EXCLUDE
        REGEX "device/(rhi|graph|passes|tests)(/|$)|device/(pipeline-calls|lobe-maps)[.]hpp$" EXCLUDE
        REGEX "device/(d3d12|webgpu|vulkan)/(effects|draws|clusters|scene-view|page-view|scene-programs|scene-traits|scene-table|pictures)[.]hpp$" EXCLUDE
        REGEX "device/(d3d12|vulkan)/(cull|lobes)[.]hpp$" EXCLUDE
        REGEX "device/webgpu/depth-shaders[.]hpp$" EXCLUDE
        REGEX "device/vulkan/(field|output|raster-switch|ray-shadow-pass|scene-effects)[.]hpp$" EXCLUDE
        REGEX "device/d3d12/(adaptive-resolve|diffuse|hidden|ray-shadows)[.]hpp$" EXCLUDE
        REGEX "device/webgpu/(submission-check|parts)[.]hpp$" EXCLUDE
        REGEX "device/(d3d12|webgpu|vulkan)/upscale-part[.]hpp$|device/vulkan/(transport-passes|scene-update)[.]hpp$|device/d3d12/upscale/(steps|vendor-part)[.]hpp$" EXCLUDE
        REGEX "device/(d3d12|webgpu)/(open-sky|fog|contact-shadows|sky|reflections|targets|view-image|terrain-layers|next-window)[.]hpp$" EXCLUDE
        REGEX "device/vulkan/(test-scene|test-sky|hdr-tests|light-surfaces|reflection|depth-pass|page-marks|open-sky|terrain)[.]hpp$" EXCLUDE
        REGEX "input/(backend|table|hid|hid-windows).hpp$|physics/internal.hpp$|save/(pack|storage).hpp$|navigation/(air|map|notes|overview|sort|test-scenes|tile|walkers).hpp$|text/test-font.hpp$" EXCLUDE)
if(TARGET raysynapse-sound) # The library contains stb_vorbis, dr_mp3 and a table trained on recordings.
    install(FILES sound/third-party/LICENSE.txt DESTINATION "${_rs_data}/licenses" RENAME sound.txt)
    install(FILES sound/third-party/speech.txt DESTINATION "${_rs_data}/licenses")
endif()
if(TARGET raysynapse-physics) # The library contains Jolt Physics.
    install(FILES "${jolt_SOURCE_DIR}/LICENSE" DESTINATION "${_rs_data}/licenses" RENAME physics.txt)
endif()
if(TARGET raysynapse-navigation) # The library contains a modified copy of Recast.
    install(FILES navigation/recast/License.txt DESTINATION "${_rs_data}/licenses" RENAME navigation.txt)
endif()
if(TARGET raysynapse-shaping) # The library contains HarfBuzz and SheenBidi.
    install(FILES "${harfbuzz_SOURCE_DIR}/COPYING" DESTINATION "${_rs_data}/licenses" RENAME harfbuzz.txt)
    install(FILES "${sheenbidi_SOURCE_DIR}/LICENSE" DESTINATION "${_rs_data}/licenses" RENAME sheenbidi.txt)
endif()
if(TARGET raysynapse-text AND NOT TARGET raysynapse-device)
    install(FILES device/hud.hpp DESTINATION "${_rs_headers}/device")
endif()
if(TARGET raysynapse-device AND NOT TARGET raysynapse-materials)
    install(FILES materials/environment.hpp materials/probes.hpp DESTINATION "${_rs_headers}/materials")
endif()
if(NOT TARGET raysynapse-assets)
    if(TARGET raysynapse-animation)
        install(FILES assets/pack.hpp DESTINATION "${_rs_headers}/assets")
    endif()
    if(TARGET raysynapse-materials OR TARGET raysynapse-device OR TARGET raysynapse-animation)
        install(FILES assets/tool-revision.hpp DESTINATION "${_rs_headers}/assets")
    endif()
endif()
if(TARGET raysynapse-material-editor)
    install(FILES materials/panel.js materials/editor.cmake DESTINATION "${_rs_data}/raysynapse/materials")
endif()

set(_rs_threads OFF)
if(TARGET raysynapse-sound AND NOT WIN32 AND NOT EMSCRIPTEN)
    set(_rs_threads ON)
endif()
if((TARGET raysynapse-physics OR TARGET raysynapse-save OR TARGET raysynapse-navigation) AND NOT EMSCRIPTEN)
    set(_rs_threads ON)
endif()
if(TARGET raysynapse-assets-stream)
    # In the source tree this optional library is only built if a host links it.
    set_property(TARGET raysynapse-assets-stream PROPERTY EXCLUDE_FROM_ALL OFF)
    get_target_property(_rs_stream_links raysynapse-assets-stream INTERFACE_LINK_LIBRARIES)
    if("Threads::Threads" IN_LIST _rs_stream_links)
        set(_rs_threads ON)
    endif()
endif()
set(_rs_modules)
foreach(module IN ITEMS render assets assets-stream animation stage materials material-io
                        material-editor editor text shaping sound input save navigation physics device upscale)
    if(TARGET raysynapse-${module})
        set_property(TARGET raysynapse-${module} PROPERTY EXPORT_NAME "${module}")
        install(TARGETS raysynapse-${module} EXPORT RaySynapseTargets
                ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
        list(APPEND _rs_modules "${module}")
    endif()
endforeach()
install(EXPORT RaySynapseTargets NAMESPACE RaySynapse:: DESTINATION "${_rs_config}")
configure_package_config_file(cmake/RaySynapseConfig.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/RaySynapseConfig.cmake"
    INSTALL_DESTINATION "${_rs_config}" PATH_VARS _rs_data)
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/RaySynapseConfigVersion.cmake"
    VERSION "${_rs_version}" COMPATIBILITY ExactVersion)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/RaySynapseConfig.cmake"
              "${CMAKE_CURRENT_BINARY_DIR}/RaySynapseConfigVersion.cmake"
        DESTINATION "${_rs_config}")
