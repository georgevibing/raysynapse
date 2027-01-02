cmake_minimum_required(VERSION 3.28)
option(RAYSYNAPSE_USE_PACKAGE "Link an installed C++ SDK and keep the checkout for content tools" OFF)
if(NOT RAYSYNAPSE_USE_PACKAGE)
    # ./dev builds carry the Windows C++ runtime. A package build uses the caller's CRT setting.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
project(Game LANGUAGES CXX)

# ./dev passes the renderer that raysynapse.json pins. In an IDE set RAYSYNAPSE_ROOT to
# the folder ./dev doctor prints.
set(RAYSYNAPSE_ROOT "" CACHE PATH "Folder of the RaySynapse renderer")
set(engine "${RAYSYNAPSE_ROOT}")
cmake_path(ABSOLUTE_PATH engine BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
if(RAYSYNAPSE_USE_PACKAGE)
    if(NOT RAYSYNAPSE_ROOT OR NOT EXISTS "${engine}/examples/starter/import.mjs" OR
       NOT EXISTS "${engine}/examples/starter/publish.mjs")
        message(FATAL_ERROR "Set RAYSYNAPSE_ROOT to the matching renderer checkout for its content tools. Use CMAKE_PREFIX_PATH for the installed SDK.")
    endif()
elseif(NOT RAYSYNAPSE_ROOT OR NOT EXISTS "${engine}/raysynapse/CMakeLists.txt")
    message(FATAL_ERROR "No RaySynapse renderer at \"${RAYSYNAPSE_ROOT}\". Build with ./dev, or set RAYSYNAPSE_ROOT.")
endif()
# raysynapse.json holds the title. The template itself has none and builds as "My game".
set(GAME_TITLE "My game")
set(GAME_ID "")
set(GAME_DOWNLOAD "")
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/raysynapse.json")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS raysynapse.json)
    file(READ raysynapse.json settings)
    string(JSON GAME_TITLE GET "${settings}" title)
    # Optional. Identifies settings and saves. Set it before changing the title of a released game.
    string(JSON GAME_ID ERROR_VARIABLE none GET "${settings}" id)
    if(none)
        set(GAME_ID "")
    endif()
    # Optional. Address of a native download, shown when the browser cannot run the game.
    string(JSON GAME_DOWNLOAD ERROR_VARIABLE none GET "${settings}" download)
    if(none)
        set(GAME_DOWNLOAD "")
    endif()
endif()

# GPU-driven level of detail for models with many triangles. The import builds clusters for models above its triangle
# threshold. OFF draws discrete detail levels only. See docs/virtual-geometry.md in the renderer.
set(GAME_VIRTUAL_GEOMETRY ON)
# ON stores the detail of cluster geometry and of large images in a .pages file beside each model. The game streams the
# parts that the camera needs, which shortens the start and lowers memory use.
set(GAME_STREAM_MODELS OFF)
# ON keeps the skeleton of models without clips, for facial animation, secondary motion and procedural poses. Avatars
# and skinned models with shape keys always keep it.
set(GAME_KEEP_SKELETONS OFF)

# Optional upscaling menus. OFF keeps the existing renderer and shader payload unchanged.
option(GAME_UPSCALING "Prepare the upscaling mode and technique menus" OFF)

set(GAME_TEXTURES "fast" CACHE STRING "Texture packing mode: fast or compressed")
if(NOT GAME_TEXTURES STREQUAL "fast" AND NOT GAME_TEXTURES STREQUAL "compressed")
    message(FATAL_ERROR "Unknown GAME_TEXTURES=\"${GAME_TEXTURES}\". Use fast or compressed.")
endif()
if(RAYSYNAPSE_USE_PACKAGE)
    find_package(RaySynapse CONFIG REQUIRED COMPONENTS device stage text sound input save)
    get_target_property(device_features RaySynapse::device INTERFACE_COMPILE_DEFINITIONS)
    if(GAME_TEXTURES STREQUAL "compressed" AND NOT "RAYSYNAPSE_BASIS_TRANSCODER=1" IN_LIST device_features)
        message(FATAL_ERROR "GAME_TEXTURES=compressed needs an SDK built with RAYSYNAPSE_BASIS_TRANSCODER=ON. Install that SDK or use -DGAME_TEXTURES=fast.")
    endif()
else()
    set(RAYSYNAPSE_BUILD_DEVICE ON)
    set(RAYSYNAPSE_BUILD_ASSETS ON)
    set(RAYSYNAPSE_BUILD_ANIMATION ON)
    set(RAYSYNAPSE_BUILD_TEXT ON)
    set(RAYSYNAPSE_BUILD_SOUND ON)
    set(RAYSYNAPSE_BUILD_INPUT ON)
    set(RAYSYNAPSE_BUILD_SAVE ON)
    # Keep default ./dev offline: enable the Basis transcoder when packing compressed textures or
    # when the unified cache already holds the C++ sources. Recompute whenever GAME_TEXTURES or the
    # Basis cache changes so a stale OFF from an earlier ./dev build never leaks into ./dev package.
    set(_starter_basis_cache "${RAYSYNAPSE_BASIS_CACHE_DIR}")
    if(NOT _starter_basis_cache AND DEFINED ENV{RAYSYNAPSE_BASIS_DIR} AND NOT "$ENV{RAYSYNAPSE_BASIS_DIR}" STREQUAL "")
        set(_starter_basis_cache "$ENV{RAYSYNAPSE_BASIS_DIR}")
    endif()
    if(NOT _starter_basis_cache AND EXISTS "${engine}/out/tools/basis-1.50.0.2/transcoder/basisu_transcoder.cpp")
        set(_starter_basis_cache "${engine}/out/tools/basis-1.50.0.2")
    endif()
    if(GAME_TEXTURES STREQUAL "compressed" OR (_starter_basis_cache AND EXISTS "${_starter_basis_cache}/transcoder/basisu_transcoder.cpp"))
        set(_starter_want_transcoder ON)
    else()
        set(_starter_want_transcoder OFF)
    endif()
    if(NOT DEFINED RAYSYNAPSE_BASIS_TRANSCODER)
        set(_GAME_TRANSCODER_AUTO ON CACHE INTERNAL "")
        set(RAYSYNAPSE_BASIS_TRANSCODER ${_starter_want_transcoder} CACHE BOOL "Enable optional pinned Basis Universal transcoder for runtime UASTC textures" FORCE)
    elseif(_GAME_TRANSCODER_AUTO AND (NOT GAME_TEXTURES STREQUAL "${_GAME_LAST_TEXTURES}" OR NOT _starter_basis_cache STREQUAL "${_GAME_LAST_BASIS_CACHE}"))
        set(RAYSYNAPSE_BASIS_TRANSCODER ${_starter_want_transcoder} CACHE BOOL "Enable optional pinned Basis Universal transcoder for runtime UASTC textures" FORCE)
    elseif(NOT DEFINED _GAME_TRANSCODER_AUTO)
        set(_GAME_TRANSCODER_AUTO OFF CACHE INTERNAL "")
    endif()
    set(_GAME_LAST_TEXTURES "${GAME_TEXTURES}" CACHE INTERNAL "")
    set(_GAME_LAST_BASIS_CACHE "${_starter_basis_cache}" CACHE INTERNAL "")
    if(GAME_TEXTURES STREQUAL "compressed" AND NOT RAYSYNAPSE_BASIS_TRANSCODER)
        message(FATAL_ERROR "GAME_TEXTURES=compressed requires RAYSYNAPSE_BASIS_TRANSCODER=ON. Reconfigure with -DRAYSYNAPSE_BASIS_TRANSCODER=ON or use -DGAME_TEXTURES=fast.")
    endif()
    set(BUILD_TESTING OFF)
    add_subdirectory("${engine}/raysynapse" raysynapse)
endif()

set(player "${CMAKE_BINARY_DIR}/player")
set(content "${player}/content")
add_executable(game main.cpp)
target_compile_features(game PRIVATE cxx_std_23)
if(NOT GAME_ID)
    set(GAME_ID "${GAME_TITLE}")
endif()
target_compile_definitions(game PRIVATE GAME_TITLE="${GAME_TITLE}" GAME_ID="${GAME_ID}")
if(RAYSYNAPSE_USE_PACKAGE)
    target_link_libraries(game PRIVATE RaySynapse::device RaySynapse::stage RaySynapse::text RaySynapse::sound RaySynapse::input RaySynapse::save)
else()
    target_link_libraries(game PRIVATE RaySynapse::device RaySynapse::stage RaySynapse::text RaySynapse::sound RaySynapse::input RaySynapse::save)
endif()
set_target_properties(game PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${player}")
# Windows recognises game.exe as a known game and starts its Game Bar, which can stall the first seconds of play. ./dev
# package names the program after the title.
if(WIN32)
    set_target_properties(game PROPERTIES OUTPUT_NAME playtest)
endif()
raysynapse_stage_pipeline(game)
raysynapse_stage_output(game)
if(GAME_UPSCALING)
    target_compile_definitions(game PRIVATE GAME_UPSCALING=1)
endif()
raysynapse_stage_bloom(game) # Quality::bloomPyramid on Medium and High (raster.hpp).
raysynapse_stage_focus(game) # Quality::focusBlur, for a camera with a lens.stop.
raysynapse_stage_photometric(game)
raysynapse_stage_lobes(game) # Glass, cloth, brushed metal, car paint, skin, eyes and hair. See raster.hpp.
raysynapse_stage_scatter(game) # Light that spreads under skin at Medium and High.
raysynapse_stage_contact_shadows(game) # Screen-space contact shadows at Medium and High. See raster.hpp.
raysynapse_stage_ray_shadows(game) # Ray-traced shadows at High, on Windows adapters with ray tracing.
raysynapse_stage_reflections(game) # Glossy surfaces at High. See raster.hpp.
raysynapse_stage_fog(game)
raysynapse_stage_hud(game)
set(import_options)
if(NOT GAME_VIRTUAL_GEOMETRY)
    target_compile_definitions(game PRIVATE GAME_NO_VIRTUAL_GEOMETRY=1) # Read in raster.hpp.
    set(import_options --no-virtual-geometry)
endif()
if(GAME_STREAM_MODELS)
    target_compile_definitions(game PRIVATE GAME_STREAM_MODELS=1) # Read in host/world.hpp.
    if(RAYSYNAPSE_USE_PACKAGE)
        target_link_libraries(game PRIVATE RaySynapse::assets-stream)
    else()
        target_link_libraries(game PRIVATE RaySynapse::assets-stream)
    endif()
    list(APPEND import_options --stream)
endif()
set(model_options ${import_options})
if(GAME_KEEP_SKELETONS)
    list(APPEND model_options --animated)
endif()
# Surface shaders. List the same names in looks.hpp, used by raster.hpp.
raysynapse_stage_material(game NAME toon SOURCE shaders/toon.slang)
raysynapse_stage_material(game NAME dissolve SOURCE shaders/dissolve.slang)
# VERTEX also stages the vertex programs for a shader that defines materialVertex.
raysynapse_stage_material(game NAME wobble SOURCE shaders/wobble.slang VERTEX)
# Bounce light at Medium and High (bounceLight in raster.hpp). It needs every surface shader, so it runs at the end of
# this file, after all raysynapse_stage_material calls.
cmake_language(DEFER CALL raysynapse_stage_diffuse_grid game)
if(GAME_UPSCALING)
    # Read the complete camera/material list after the deferred grid variants above.
    cmake_language(DEFER CALL raysynapse_stage_upscaling game)
endif()
if(WIN32 AND NOT RAYSYNAPSE_USE_PACKAGE AND COMMAND raysynapse_stage_upscale_notices)
    raysynapse_stage_upscale_notices(game)
endif()

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/game.json")
    message(FATAL_ERROR "game.json is missing. It names the player model and its actions. README.md shows an example.")
endif()
# Import every model and copy the fonts. Each build detects new and removed files.
find_program(NODE_EXECUTABLE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(importer "${engine}/examples/starter/import.mjs")
set(import_writers)
if(EXISTS "${engine}/raysynapse/assets/CMakeLists.txt")
    foreach(_writer IN ITEMS
        "${engine}/raysynapse/assets/pack.mjs"
        "${engine}/raysynapse/assets/convert.mjs"
        "${engine}/raysynapse/assets/pictures.mjs"
        "${engine}/packages/readers/index.mjs"
        "${engine}/packages/readers/usd.mjs"
        "${engine}/packages/readers/scene.wasm"
        "${engine}/raysynapse/assets/geometry.mjs"
        "${engine}/raysynapse/assets/tangents.mjs"
        "${engine}/raysynapse/assets/formats.mjs"
        "${engine}/raysynapse/assets/levels.mjs"
        "${engine}/raysynapse/assets/simpler.mjs"
        "${engine}/raysynapse/assets/clusters.mjs"
        "${engine}/raysynapse/assets/cluster-pack.mjs"
        "${engine}/raysynapse/assets/cluster-skin.mjs"
        "${engine}/raysynapse/assets/skinned.mjs"
        "${engine}/raysynapse/assets/mips.mjs"
        "${engine}/raysynapse/assets/tool-revision.mjs"
        "${engine}/raysynapse/animation/pack.mjs"
        "${engine}/raysynapse/animation/model.mjs"
        "${engine}/raysynapse/animation/level.mjs"
        "${engine}/raysynapse/animation/shots.mjs")
        if(NOT EXISTS "${_writer}")
            message(FATAL_ERROR "Missing RaySynapse pack writer dependency: ${_writer}")
        endif()
        list(APPEND import_writers "${_writer}")
    endforeach()
    file(SHA256 "${engine}/raysynapse/assets/tool-revision.mjs" tool_revision_digest)
else()
    set(tool_revision_digest "none")
endif()
# Remove the kinds that models/ holds only as sources. ./dev reads this line too.
set(MODEL_KINDS glb gltf vrm fbx obj stl ply usdz usd usda usdc)
list(TRANSFORM MODEL_KINDS PREPEND "models/*." OUTPUT_VARIABLE model_files)
file(GLOB models CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/models" ${model_files})
# Images, material files and USD layers that a model can reference. A .glb embeds its own.
file(GLOB_RECURSE model_parts CONFIGURE_DEPENDS "models/*")
list(FILTER model_parts EXCLUDE REGEX "\\.(glb|gltf|vrm|fbx|obj|stl|ply|usdz)$|/\\.[^/]*$")
string(SHA256 model_part_names "${model_parts}")
file(GLOB fonts CONFIGURE_DEPENDS "fonts/*")
# Compile into the build tree. Never change the working player at configure time.
set(stage "${CMAKE_BINARY_DIR}/imports")
# Only player.model and player.actions affect model sidecars. Stamp them so non-player
# game.json edits skip model re-imports via Ninja restat while still validating game.json.
# Fall back directly to game.json with older or stub tools that lack --player-key.
set(model_game_dep "${CMAKE_CURRENT_SOURCE_DIR}/game.json")
if(EXISTS "${importer}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${importer}")
    file(STRINGS "${importer}" _has_player_key REGEX "--player-key" LIMIT_COUNT 1)
    if(_has_player_key)
        set(player_key "${stage}/player-key.sha256")
        set(player_key_deps "${CMAKE_CURRENT_SOURCE_DIR}/game.json" "${importer}")
        foreach(_game_dep IN ITEMS
            "${engine}/examples/starter/game-schema.mjs"
            "${engine}/examples/starter/errors.mjs")
            if(EXISTS "${_game_dep}")
                list(APPEND player_key_deps "${_game_dep}")
            endif()
        endforeach()
        add_custom_command(OUTPUT "${player_key}"
            COMMAND "${NODE_EXECUTABLE}" "${importer}" --player-key "${CMAKE_CURRENT_SOURCE_DIR}" "${player_key}"
            DEPENDS ${player_key_deps}
            COMMENT "Checking player settings in game.json" VERBATIM)
        set(model_game_dep "${player_key}")
    endif()
endif()
set(packs)
set(files "${content}/models/list.txt" "${content}/models/scene.txt")
set(names "")
foreach(model IN LISTS models)
    # hero.fbx beside hero.glb is its source.
    cmake_path(REPLACE_EXTENSION model LAST_ONLY glb OUTPUT_VARIABLE twin)
    if(NOT model STREQUAL twin AND twin IN_LIST models)
        continue()
    endif()
    # robot.glb becomes robot.pack, and tree.fbx becomes tree.fbx.pack.
    set(pack "${model}.pack")
    set(parts)
    set(part_names "")
    if(model MATCHES "\\.[gG][lL][bB]$")
        cmake_path(REPLACE_EXTENSION model LAST_ONLY pack OUTPUT_VARIABLE pack)
    else()
        set(parts ${model_parts})
        set(part_names ":${model_part_names}")
    endif()
    set(source "${CMAKE_CURRENT_SOURCE_DIR}/models/${model}")
    # Replacing a GLB from an archive can move its modification time backwards.
    file(SHA256 "${source}" digest)
    file(GENERATE OUTPUT "${stage}/${pack}.sha256" CONTENT "${digest}:${GAME_TEXTURES}:${tool_revision_digest}${part_names}${model_options}")
    # game.json names the player and the clips its actions need. A missing clip stops here.
    add_custom_command(OUTPUT "${stage}/${pack}"
        COMMAND "${NODE_EXECUTABLE}" "${importer}" "${source}" "${stage}/${pack}" --project "${CMAKE_CURRENT_SOURCE_DIR}" --textures "${GAME_TEXTURES}" ${model_options}
        DEPENDS "${source}" ${parts} "${stage}/${pack}.sha256" "${importer}" ${import_writers} "${model_game_dep}"
        COMMENT "Importing models/${model}" VERBATIM)
    list(APPEND packs "${stage}/${pack}")
    list(APPEND files "${content}/models/${pack}")
    string(APPEND names "${pack}\n")
endforeach()
file(GENERATE OUTPUT "${stage}/list.txt" CONTENT "${names}")
# Every .glb in levels/ becomes one .level file: its models, lights, cameras and properties.
# "level" in game.json picks the one the game shows. See docs/levels.md.
file(GLOB levels CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/levels" "levels/*.glb")
set(level_names "")
foreach(level IN LISTS levels)
    cmake_path(REPLACE_EXTENSION level LAST_ONLY level OUTPUT_VARIABLE file)
    set(source "${CMAKE_CURRENT_SOURCE_DIR}/levels/${level}")
    file(SHA256 "${source}" digest)
    file(GENERATE OUTPUT "${stage}/${file}.sha256" CONTENT "${digest}:${GAME_TEXTURES}:${tool_revision_digest}${import_options}")
    add_custom_command(OUTPUT "${stage}/${file}"
        COMMAND "${NODE_EXECUTABLE}" "${importer}" --level "${source}" "${stage}/${file}" --textures "${GAME_TEXTURES}" ${import_options}
        DEPENDS "${source}" "${stage}/${file}.sha256" "${importer}" ${import_writers}
        COMMENT "Importing levels/${level}" VERBATIM)
    list(APPEND packs "${stage}/${file}")
    list(APPEND files "${content}/models/${file}")
    string(APPEND level_names "${file}\n")
endforeach()
file(GENERATE OUTPUT "${stage}/levels.txt" CONTENT "${level_names}")
list(APPEND files "${content}/models/levels.txt")
set(publisher "${engine}/examples/starter/publish.mjs")
# The actions that main.cpp plays on the player. An animated player needs each of them under player.actions in
# game.json; the build fails on a missing one. Keep this list in step with main.cpp. game.json can hold further actions,
# and a player without clips needs none.
set(GAME_ACTIONS idle walk)
list(JOIN GAME_ACTIONS "," actions)
# Let the live editor run the same importer without reconfiguring the graphics toolchain.
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/live-actions.txt" CONTENT "${actions}")
add_custom_command(OUTPUT ${files}
    COMMAND "${NODE_EXECUTABLE}" "${publisher}" "${stage}" "${content}/models" "${CMAKE_CURRENT_SOURCE_DIR}" --actions "${actions}"
    DEPENDS ${packs} "${stage}/list.txt" "${stage}/levels.txt" "${publisher}" "${CMAKE_CURRENT_SOURCE_DIR}/game.json"
    COMMENT "Installing the complete model set" VERBATIM)
foreach(font IN LISTS fonts)
    cmake_path(GET font FILENAME name)
    add_custom_command(OUTPUT "${content}/fonts/${name}"
        COMMAND "${CMAKE_COMMAND}" -E copy "${font}" "${content}/fonts/${name}"
        DEPENDS "${font}" COMMENT "Copying fonts/${name}" VERBATIM)
    list(APPEND files "${content}/fonts/${name}")
endforeach()
# Every .wav, .ogg and .mp3 in sounds/ and its folders. main.cpp plays them by name. See docs/sound.md.
file(GLOB_RECURSE sounds CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "sounds/*.wav" "sounds/*.ogg" "sounds/*.mp3")
foreach(sound IN LISTS sounds)
    add_custom_command(OUTPUT "${content}/${sound}"
        COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_SOURCE_DIR}/${sound}" "${content}/${sound}"
        DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${sound}" COMMENT "Copying ${sound}" VERBATIM)
    list(APPEND files "${content}/${sound}")
endforeach()
add_custom_target(content DEPENDS ${files})
add_dependencies(game content)

if(EMSCRIPTEN)
    target_sources(game PRIVATE host/web.cpp)
    set_target_properties(game PROPERTIES SUFFIX ".js" CXX_SCAN_FOR_MODULES OFF)
    set_property(TARGET game APPEND PROPERTY LINK_DEPENDS ${files})
    target_link_options(game PRIVATE -sMODULARIZE=1 -sEXPORT_ES6=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576
        -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1 -sEXPORTED_RUNTIME_METHODS=UTF8ToString,FS --no-entry)
    foreach(file IN LISTS files)
        cmake_path(RELATIVE_PATH file BASE_DIRECTORY "${player}" OUTPUT_VARIABLE name)
        target_link_options(game PRIVATE "SHELL:--preload-file \"${file}@/${name}\"")
    endforeach()
    configure_file(host/web/index.html "${player}/index.html" @ONLY)
    # .js instead of .mjs: some web hosts serve .mjs with a MIME type that browsers refuse.
    configure_file(host/web/host.js "${player}/host.js" COPYONLY)
    configure_file(host/web/support.js "${player}/support.js" COPYONLY)
elseif(WIN32)
    target_sources(game PRIVATE host/windows.cpp)
    target_compile_definitions(game PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    target_link_libraries(game PRIVATE user32)
    if(MSVC)
        # /bigobj raises the section limit of an object file, which a debug build of a large main.cpp can exceed.
        target_compile_options(game PRIVATE /W4 /permissive- /Zc:__cplusplus /utf-8 /EHsc /bigobj)
        # No console window when started from Explorer.
        target_link_options(game PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup)
    endif()
else()
    message(FATAL_ERROR "Build on Windows, or for the browser with node run.mjs --web")
endif()
