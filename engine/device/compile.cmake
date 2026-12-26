# Shared by the stock forward pass and host pipelines. Passes may add -D flags.
function(engine_shader output directory name source entry stage)
    find_program(SLANGC slangc REQUIRED NO_CMAKE_FIND_ROOT_PATH)
    if(EMSCRIPTEN)
        set(format wgsl)
        set(flags -DWEB=1)
        # A browser guards Slang's open loops with a counter of its own, which GPUs run slower.
        find_program(ENGINE_NODE node REQUIRED NO_CMAKE_FIND_ROOT_PATH)
        set(loops "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/plain-loops.mjs")
        set(finish COMMAND "${ENGINE_NODE}" "${loops}" "${directory}/${name}.${format}")
    else()
        set(format dxil)
        set(flags -profile sm_6_5)
        set(loops)
        set(finish)
    endif()
    get_filename_component(folder "${source}" DIRECTORY)
    file(GLOB deps CONFIGURE_DEPENDS "${folder}/*.slang" "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/shaders/*.slang"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../materials/*.slang")
    set(file "${directory}/${name}.${format}")
    set(options -target "${format}" -matrix-layout-column-major -O2 ${flags} ${ARGN})
    # A host can ask how a program is compiled, to compile the surface shaders of others the same way.
    set_property(GLOBAL PROPERTY "ENGINE_RECIPE_${file}" "${name};${source};${entry};${stage};${options}")
    add_custom_command(OUTPUT "${file}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${directory}"
        COMMAND "${SLANGC}" "${source}" -stage "${stage}" -entry "${entry}"
            -I "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../.." ${options} -o "${file}"
        ${finish}
        DEPENDS ${deps} ${loops} ${ENGINE_SHADER_DEPENDS} VERBATIM)
    # Remember the exact camera recipe, including host shader includes. Only an
    # explicitly staged target will build and package its grid variants.
    if(entry STREQUAL "psScene" AND "-DPHOTOMETRIC=1" IN_LIST ARGN AND NOT "-DBARE_CAMERA=1" IN_LIST ARGN AND
       NOT "-DINDIRECT_SURFACES=1" IN_LIST ARGN AND NOT "-DRAY=1" IN_LIST ARGN AND
       NOT "-DDIFFUSE_GRID=1" IN_LIST ARGN AND NOT "-DPLAIN_MATERIAL=1" IN_LIST ARGN AND
       NOT "-DBAKED_LIGHT=1" IN_LIST ARGN AND NOT "-DSURFACE_ONLY=1" IN_LIST ARGN)
        set_property(GLOBAL PROPERTY "ENGINE_GRID_${file}" "${name};${source};${entry};${stage};${ARGN}")
        set_property(GLOBAL PROPERTY "ENGINE_GRID_DEPS_${file}" "${ENGINE_SHADER_DEPENDS}")
    endif()
    # Baked light adds vertex values, so it needs a variant of both camera stages. Skip the
    # programs of settings that Quality::bakedLight refuses.
    set(eligible FALSE)
    if(entry STREQUAL "psScene" AND "-DPHOTOMETRIC=1" IN_LIST ARGN)
        set(eligible TRUE)
        if("-DSHADOW_PAGES=1" IN_LIST ARGN AND NOT "-DCENTER_PAGES=1" IN_LIST ARGN)
            set(eligible FALSE)
        endif()
    elseif(entry STREQUAL "vsScene" AND NOT "-DSHADOW_PAGES=1" IN_LIST ARGN)
        if(EMSCRIPTEN OR "-DPRECISE_CAMERA=1" IN_LIST ARGN)
            set(eligible TRUE)
        endif()
    endif()
    foreach(option IN ITEMS BAKED_LIGHT DIFFUSE_GRID INDIRECT_SURFACES RAY PLAIN_MATERIAL JOINT_FILTER
            SAMPLE_CUTOUTS DIFFERENTIAL_MOTION BARE_CAMERA SURFACE_ONLY CLUSTERS)
        if("-D${option}=1" IN_LIST ARGN)
            set(eligible FALSE)
        endif()
    endforeach()
    if(eligible)
        set_property(GLOBAL PROPERTY "ENGINE_BAKED_${file}" "${name};${source};${entry};${stage};${ARGN}")
        set_property(GLOBAL PROPERTY "ENGINE_BAKED_DEPS_${file}" "${ENGINE_SHADER_DEPENDS}")
    endif()
    # The air of the open sky, and that with rain, snow and wet ground. On Windows each is a variant of every camera pixel
    # program, of grid and baked ones too, so that all other games keep theirs. The browser leaves the same code out with a
    # pipeline constant.
    if(NOT EMSCRIPTEN AND entry STREQUAL "psScene" AND "-DPHOTOMETRIC=1" IN_LIST ARGN AND NOT "-DRAY=1" IN_LIST ARGN AND
       NOT "-DATMOSPHERE=1" IN_LIST ARGN AND NOT "-DWEATHER=1" IN_LIST ARGN AND NOT "-DSKY=1" IN_LIST ARGN)
        foreach(kind IN ITEMS SKY WEATHER)
            set_property(GLOBAL PROPERTY "ENGINE_${kind}_${file}" "${name};${source};${entry};${stage};${ARGN}")
            set_property(GLOBAL PROPERTY "ENGINE_${kind}_DEPS_${file}" "${ENGINE_SHADER_DEPENDS}")
        endforeach()
    endif()
    # On Windows a stock camera with shadow pages has a second program for frames where only the
    # sun casts a shadow. The browser leaves the same code out with a pipeline constant.
    if(NOT EMSCRIPTEN AND entry STREQUAL "psScene" AND "-DCENTER_PAGES=1" IN_LIST ARGN)
        set(extra ${ARGN})
        list(FILTER extra INCLUDE REGEX "^-D(MATERIAL|LOBES|SAMPLE_CUTOUTS|BARE_CAMERA|SURFACE_ONLY|SKY|WEATHER)=1$")
        if(NOT extra)
            engine_shader(bare "${directory}" "bare-${name}" "${source}" "${entry}" "${stage}" ${ARGN} -DBARE_CAMERA=1)
            list(APPEND file "${bare}")
        endif()
    endif()
    set(${output} "${file}" PARENT_SCOPE)
endfunction()
