# The steps of virtual geometry that one thread runs, compiled for the CPU: what a list does that is too short.
find_program(SLANGC slangc REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(steps "${CMAKE_CURRENT_BINARY_DIR}/cluster-steps-cpu.hpp")
set(root "${CMAKE_CURRENT_SOURCE_DIR}/../..")
add_custom_command(OUTPUT "${steps}"
    COMMAND "${SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/steps.slang" -stage compute -entry clusterSteps
        -I "${root}" -target cpp -O2 -o "${steps}"
    DEPENDS steps.slang "${root}/raysynapse/device/shaders/clusters.slang" "${root}/raysynapse/device/shaders/types.slang"
        "${root}/raysynapse/device/shaders/occluded.slang" "${root}/raysynapse/device/shaders/cluster-pose.slang" VERBATIM)
add_executable(cluster-steps main.cpp "${steps}")
target_compile_features(cluster-steps PRIVATE cxx_std_23)
target_link_libraries(cluster-steps PRIVATE RaySynapse::render)
set_target_properties(cluster-steps PROPERTIES CXX_SCAN_FOR_MODULES OFF)
target_include_directories(cluster-steps PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${root}/raysynapse/device")
add_test(NAME cluster-steps COMMAND cluster-steps)
