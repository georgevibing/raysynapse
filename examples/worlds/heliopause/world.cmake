# Shaders and content of Heliopause. WORLD_TARGET and WORLD_SOURCE come from ../CMakeLists.txt.
# The scripts in author/ make the content, in this order: dunes.py and land.py for land.bin, textures.py,
# sky.py and maps.mjs for maps.glb, gate.py, props.py and compact.mjs for kit.glb.
foreach(name IN ITEMS sand metal stone)
    raysynapse_stage_material(${WORLD_TARGET} NAME heliopause_${name} SOURCE "${WORLD_SOURCE}/shaders/${name}.slang")
endforeach()
foreach(name IN ITEMS sky dust cable)
    raysynapse_stage_material(${WORLD_TARGET} NAME heliopause_${name} SOURCE "${WORLD_SOURCE}/shaders/${name}.slang" VERTEX)
endforeach()
world_file(land.bin land.bin)
world_model(maps.pack maps.glb --textures compressed)
world_model(kit.pack kit.glb --textures compressed)
if(NOT EMSCRIPTEN)
    add_executable(heliopause-tests "${WORLD_SOURCE}/tests.cpp")
    target_compile_features(heliopause-tests PRIVATE cxx_std_23)
    target_link_libraries(heliopause-tests PRIVATE RaySynapse::render RaySynapse::device)
endif()
