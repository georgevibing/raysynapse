target_sources(raysynapse-device PRIVATE
    context.cpp display.cpp geometry.cpp bend.cpp particles.cpp rays.cpp pipeline.cpp capture.cpp capture-tool.cpp device.cpp ../capture-tool.cpp ../picture-file.cpp)
target_compile_definitions(raysynapse-device PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
target_link_libraries(raysynapse-device PRIVATE d3d12 dxgi dxguid ole32 shell32)
if(MSVC)
    # Without /bigobj a debug build of transport.cpp has more sections than an object file may hold.
    target_compile_options(raysynapse-device PRIVATE /W4 /WX /permissive- /Zc:__cplusplus /utf-8 /EHsc /bigobj)
endif()
add_subdirectory(upscale)
if(BUILD_TESTING)
    add_executable(raysynapse-pipeline-cache-proof ../tests/d3d12/cache-proof.cpp)
    target_link_libraries(raysynapse-pipeline-cache-proof PRIVATE RaySynapse::device)
    target_compile_definitions(raysynapse-pipeline-cache-proof PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
endif()
