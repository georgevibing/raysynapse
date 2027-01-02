# Shaders and content of The Drowned Choir. WORLD_TARGET and WORLD_SOURCE come from ../CMakeLists.txt.
raysynapse_stage_material(${WORLD_TARGET} NAME choir_solid SOURCE "${WORLD_SOURCE}/shaders/solid.slang")
raysynapse_stage_material(${WORLD_TARGET} NAME choir_light SOURCE "${WORLD_SOURCE}/shaders/light.slang" VERTEX)
set_property(TARGET ${WORLD_TARGET} PROPERTY WORLD_BAKED ON)
world_model(pieces.pack pieces.glb --textures compressed)
world_file(light.bin light.bin.gz)
if(NOT EMSCRIPTEN)
    world_file(tint.bin tint.bin) # Only worlds.exe --author reads it.
    add_executable(choir-tests "${WORLD_SOURCE}/tests.cpp")
    target_compile_features(choir-tests PRIVATE cxx_std_23)
    target_include_directories(choir-tests PRIVATE "${WORLD_SOURCE}/..")
    target_link_libraries(choir-tests PRIVATE RaySynapse::render RaySynapse::device)
endif()
