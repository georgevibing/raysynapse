# Content of Salt Flats. It has no shaders of its own: every surface is a stock material.
# WORLD_TARGET and WORLD_SOURCE come from ../CMakeLists.txt. The scripts in author/ make the files:
# person.py, pack.mjs, tidy.mjs and eyes.mjs for driver.glb, car.mjs for car.glb, set.py and pack.mjs for the others, sky.py
# for evening.hdr. worlds.exe --world flats --author makes light.env from the sky.
raysynapse_stage_lobes(${WORLD_TARGET})
raysynapse_stage_scatter(${WORLD_TARGET})
raysynapse_stage_sky(${WORLD_TARGET})
foreach(name IN ITEMS driver car trim flare set)
    world_model(${name}.pack ${name}.glb --textures compressed)
endforeach()
add_custom_command(OUTPUT "${WORLD_CONTENT}/evening.hdr"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${WORLD_CONTENT}"
    COMMAND "${WORLDS_NODE}" "${CMAKE_CURRENT_LIST_DIR}/author/rows.mjs" "${CMAKE_CURRENT_LIST_DIR}/evening.hdr" "${WORLD_CONTENT}/evening.hdr"
    DEPENDS "${CMAKE_CURRENT_LIST_DIR}/evening.hdr" "${CMAKE_CURRENT_LIST_DIR}/author/rows.mjs" COMMENT "Unrolling evening.hdr" VERBATIM)
set_property(TARGET ${WORLD_TARGET} APPEND PROPERTY WORLD_FILES "${WORLD_CONTENT}/evening.hdr")
world_file(light.env light.env)
