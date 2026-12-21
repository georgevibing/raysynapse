# Shared by the stock forward pass and host pipelines. Passes may add -D flags.
function(engine_shader output directory name source entry stage)
    find_program(SLANGC slangc REQUIRED NO_CMAKE_FIND_ROOT_PATH)
    if(EMSCRIPTEN)
        set(format wgsl)
        set(flags -DWEB=1)
    else()
        set(format dxil)
        set(flags -profile sm_6_5)
    endif()
    get_filename_component(folder "${source}" DIRECTORY)
    file(GLOB deps CONFIGURE_DEPENDS "${folder}/*.slang" "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/shaders/*.slang"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../materials/*.slang")
    set(file "${directory}/${name}.${format}")
    add_custom_command(OUTPUT "${file}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${directory}"
        COMMAND "${SLANGC}" "${source}" -stage "${stage}" -entry "${entry}"
            -I "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../.."
            -target "${format}" -matrix-layout-column-major -O2 ${flags} ${ARGN} -o "${file}"
        DEPENDS ${deps} ${ENGINE_SHADER_DEPENDS} VERBATIM)
    # Remember the exact camera recipe, including host shader includes. Only an
    # explicitly staged target will build and package its grid variants.
    if(entry STREQUAL "psScene" AND "-DPHOTOMETRIC=1" IN_LIST ARGN AND
       NOT "-DINDIRECT_SURFACES=1" IN_LIST ARGN AND NOT "-DRAY=1" IN_LIST ARGN AND
       NOT "-DDIFFUSE_GRID=1" IN_LIST ARGN AND NOT "-DPLAIN_MATERIAL=1" IN_LIST ARGN)
        set_property(GLOBAL PROPERTY "ENGINE_GRID_${file}" "grid-${name};${source};${entry};${stage};${ARGN}")
        set_property(GLOBAL PROPERTY "ENGINE_GRID_DEPS_${file}" "${ENGINE_SHADER_DEPENDS}")
    endif()
    set(${output} "${file}" PARENT_SCOPE)
endfunction()
