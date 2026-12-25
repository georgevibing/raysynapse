# Content of Salt Flats. It has no shaders of its own: every surface is a stock material.
# WORLD_TARGET and WORLD_SOURCE come from ../CMakeLists.txt. The scripts in author/ make the files:
# person.py and pack.mjs for driver.glb, car.mjs for car.glb, set.py and pack.mjs for set.glb, sky.py
# for evening.hdr. worlds.exe --world flats --author makes light.env from the sky.
engine_stage_lobes(${WORLD_TARGET})
engine_stage_scatter(${WORLD_TARGET})
engine_stage_sky(${WORLD_TARGET})
foreach(name IN ITEMS driver car trim set)
    world_model(${name}.pack ${name}.glb --textures compressed)
endforeach()
world_file(evening.hdr evening.hdr)
world_file(light.env light.env)
