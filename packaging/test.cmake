# Reuse the pinned GLM from the default core build.
cmake_minimum_required(VERSION 3.28)
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(work "${root}/out/sdk-test")
set(glm "${root}/out/core/_deps/glm-src" CACHE PATH "GLM source")
if(NOT EXISTS "${glm}/CMakeLists.txt")
    message(FATAL_ERROR "Configure the default build in out/core first or pass -Dglm=<GLM sources> before -P.")
endif()
function(run)
    execute_process(COMMAND ${ARGV} COMMAND_ERROR_IS_FATAL ANY)
endfunction()

run("${CMAKE_COMMAND}" -S "${glm}" -B "${work}/glm"
    -DGLM_BUILD_LIBRARY=OFF -DGLM_BUILD_INSTALL=ON -DGLM_BUILD_TESTS=OFF)
run("${CMAKE_COMMAND}" --install "${work}/glm" --config Release --prefix "${work}/deps")
run("${CMAKE_COMMAND}" -S "${root}" -B "${work}/sdk" -DRAYSYNAPSE_INSTALL=ON -DRAYSYNAPSE_BUILD_SAVE=ON -DRAYSYNAPSE_BUILD_NAVIGATION=ON -DCMAKE_BUILD_TYPE=Release
    -DBUILD_TESTING=OFF -DFETCHCONTENT_FULLY_DISCONNECTED=ON "-Dglm_DIR=${work}/deps/share/glm")
run("${CMAKE_COMMAND}" --build "${work}/sdk" --config Release)
run("${CMAKE_COMMAND}" --install "${work}/sdk" --config Release --prefix "${work}/original")

# Move the SDK, so that no include or target path can resolve to the original prefix.
string(RANDOM LENGTH 8 id)
set(prefix "${work}/moved ${id}")
file(RENAME "${work}/original" "${prefix}")
file(COPY "${root}/examples/first-frame" "${root}/examples/installed" DESTINATION "${work}/projects")
run("${CMAKE_COMMAND}" -S "${work}/projects/first-frame" -B "${work}/consumer"
    -DCMAKE_BUILD_TYPE=Release -DRAYSYNAPSE_USE_PACKAGE=ON "-DCMAKE_PREFIX_PATH=${prefix}"
    "-Dglm_DIR=${work}/deps/share/glm" -URaySynapse_DIR)
run("${CMAKE_COMMAND}" --build "${work}/consumer" --config Release)
run(ctest --test-dir "${work}/consumer" -C Release -V --no-tests=error)

execute_process(COMMAND "${CMAKE_COMMAND}" -S "${work}/projects/installed" -B "${work}/missing"
    "-DCMAKE_PREFIX_PATH=${prefix}" "-Dglm_DIR=${work}/deps/share/glm" -URaySynapse_DIR
    RESULT_VARIABLE status ERROR_VARIABLE error)
if(status EQUAL 0 OR NOT error MATCHES "Missing component 'device'")
    message(FATAL_ERROR "Core-only install did not reject a missing device as expected: ${error}")
endif()

# The private headers of RaySynapse::save and RaySynapse::navigation must not be installed.
if(EXISTS "${prefix}/include/raysynapse/save/storage.hpp" OR EXISTS "${prefix}/include/raysynapse/navigation/map.hpp" OR EXISTS "${prefix}/include/raysynapse/navigation/recast")
    message(FATAL_ERROR "The SDK installs a private header of RaySynapse::save or RaySynapse::navigation")
endif()
# An installed header must not include a header that an installed module leaves out. A whole module can be absent.
file(GLOB_RECURSE headers "${prefix}/include/raysynapse/*.hpp" "${prefix}/include/raysynapse/*.inl")
foreach(header IN LISTS headers)
    cmake_path(GET header PARENT_PATH folder)
    file(STRINGS "${header}" lines REGEX "^[ \t]*#[ \t]*include[ \t]+\"")
    foreach(line IN LISTS lines)
        if(line MATCHES "include[ \t]+\"([^\"]+)\"")
            cmake_path(ABSOLUTE_PATH CMAKE_MATCH_1 BASE_DIRECTORY "${folder}" NORMALIZE OUTPUT_VARIABLE needed)
            cmake_path(GET needed PARENT_PATH module)
            if(EXISTS "${module}" AND NOT EXISTS "${needed}")
                message(FATAL_ERROR "The SDK installs ${header}, but not ${needed}, which it includes")
            endif()
        endif()
    endforeach()
endforeach()
if(NOT EXISTS "${prefix}/share/raysynapse/licenses/navigation.txt")
    message(FATAL_ERROR "The SDK lacks the licence of the sources in RaySynapse::navigation")
endif()
foreach(module IN ITEMS save navigation)
    file(COPY "${root}/packaging/${module}" DESTINATION "${work}/projects")
    run("${CMAKE_COMMAND}" -S "${work}/projects/${module}" -B "${work}/consumer-${module}" -DCMAKE_BUILD_TYPE=Release
        "-DCMAKE_PREFIX_PATH=${prefix}" "-Dglm_DIR=${work}/deps/share/glm" -URaySynapse_DIR)
    run("${CMAKE_COMMAND}" --build "${work}/consumer-${module}" --config Release)
    run(ctest --test-dir "${work}/consumer-${module}" -C Release -V --no-tests=error)
endforeach()

# The physics archive contains Jolt. No header or other file of Jolt may be installed.
set(jolt "${root}/out/core/_deps/jolt-src")
if(EXISTS "${jolt}/Jolt/Jolt.h")
    run("${CMAKE_COMMAND}" -S "${root}" -B "${work}/sdk-physics" -DRAYSYNAPSE_INSTALL=ON -DRAYSYNAPSE_BUILD_PHYSICS=ON
        -DBUILD_TESTING=OFF -DCMAKE_BUILD_TYPE=Release -DFETCHCONTENT_FULLY_DISCONNECTED=ON "-DFETCHCONTENT_SOURCE_DIR_JOLT=${jolt}"
        "-Dglm_DIR=${work}/deps/share/glm")
    run("${CMAKE_COMMAND}" --build "${work}/sdk-physics" --config Release --parallel)
    run("${CMAKE_COMMAND}" --install "${work}/sdk-physics" --config Release --prefix "${work}/physics ${id}")
    file(GLOB_RECURSE leaked "${work}/physics ${id}/*olt*")
    if(leaked OR NOT EXISTS "${work}/physics ${id}/share/raysynapse/licenses/physics.txt")
        message(FATAL_ERROR "The SDK installs files of Jolt or lacks its licence: ${leaked}")
    endif()
    file(COPY "${root}/packaging/physics" DESTINATION "${work}/projects")
    run("${CMAKE_COMMAND}" -S "${work}/projects/physics" -B "${work}/consumer-physics" -DCMAKE_BUILD_TYPE=Release
        "-DCMAKE_PREFIX_PATH=${work}/physics ${id}" "-Dglm_DIR=${work}/deps/share/glm" -URaySynapse_DIR)
    run("${CMAKE_COMMAND}" --build "${work}/consumer-physics" --config Release)
    run(ctest --test-dir "${work}/consumer-physics" -C Release -V --no-tests=error)
endif()
message(STATUS "Installed consumers passed, including missing device rejection")
