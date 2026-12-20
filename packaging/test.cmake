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
run("${CMAKE_COMMAND}" -S "${root}" -B "${work}/sdk" -DRAYSYNAPSE_INSTALL=ON
    -DBUILD_TESTING=OFF -DFETCHCONTENT_FULLY_DISCONNECTED=ON "-Dglm_DIR=${work}/deps/share/glm")
run("${CMAKE_COMMAND}" --build "${work}/sdk" --config Release)
run("${CMAKE_COMMAND}" --install "${work}/sdk" --config Release --prefix "${work}/original")

# Keep the old prefix unavailable when resolving includes and target paths.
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
message(STATUS "Installed consumers passed, including missing device rejection")
