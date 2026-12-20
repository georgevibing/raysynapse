target_sources(engine-device PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/scene-pass.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/device.cpp)
# emscan-deps cannot see the generated port headers. The backend has no C++ modules.
set_property(TARGET engine-device PROPERTY CXX_SCAN_FOR_MODULES OFF)
target_compile_options(engine-device PUBLIC --use-port=emdawnwebgpu)
target_link_options(engine-device PUBLIC --use-port=emdawnwebgpu)
if(ENGINE_MATERIAL_MAPS)
    set(retirement "${CMAKE_CURRENT_SOURCE_DIR}/retirement.js")
    set(script "$<BUILD_INTERFACE:${retirement}>")
    if(RAYSYNAPSE_INSTALL)
        set(destination "${CMAKE_INSTALL_DATADIR}/raysynapse/engine/device")
        install(FILES retirement.js DESTINATION "${destination}")
        string(APPEND script "$<INSTALL_INTERFACE:$<INSTALL_PREFIX>/${destination}/retirement.js>")
    endif()
    target_link_options(engine-device PUBLIC "SHELL:--pre-js '${script}'")
    set_property(TARGET engine-device APPEND PROPERTY INTERFACE_LINK_DEPENDS "${script}")
endif()
