target_sources(engine-device PRIVATE
    context.cpp display.cpp geometry.cpp rays.cpp pipeline.cpp capture.cpp device.cpp)
target_compile_definitions(engine-device PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
target_link_libraries(engine-device PRIVATE d3d12 dxgi dxguid windowscodecs ole32)
if(MSVC)
    target_compile_options(engine-device PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /EHsc)
endif()
add_subdirectory(upscale)
