# The curve of the light probes, compiled for the CPU and compared with the sum over all directions.
find_program(SLANGC slangc REQUIRED NO_CMAKE_FIND_ROOT_PATH)
set(shape "${CMAKE_CURRENT_BINARY_DIR}/light-shape-cpu.hpp")
set(root "${CMAKE_CURRENT_SOURCE_DIR}/../..")
add_custom_command(OUTPUT "${shape}"
    COMMAND "${SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/shape.slang" -stage compute -entry shapeSample
        -I "${root}" -target cpp -O2 -o "${shape}"
    DEPENDS shape.slang "${root}/raysynapse/device/shaders/light-shape.slang" VERBATIM)
add_executable(light-shape main.cpp "${shape}")
target_compile_features(light-shape PRIVATE cxx_std_23)
set_target_properties(light-shape PROPERTIES CXX_SCAN_FOR_MODULES OFF)
target_include_directories(light-shape PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME light-shape COMMAND light-shape)

# Compare contact and capture traversal in the real Slang source, without a GPU.
function(add_contact_check name)
    set(out "${CMAKE_CURRENT_BINARY_DIR}/${name}-headers")
    file(MAKE_DIRECTORY "${out}")
    set(contact "${out}/contact-cpu.hpp")
    set(shaders "${root}/raysynapse/device/shaders")
    add_custom_command(OUTPUT "${contact}"
        COMMAND "${SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/contact.slang" -stage compute -entry checkWalk
            -I "${shaders}" ${ARGN} -target cpp -O2 -o "${contact}"
        DEPENDS contact.slang "${shaders}/diffuse-rays.slang" "${shaders}/diffuse-grid.slang" "${shaders}/light-shape.slang" VERBATIM)
    add_executable(${name} contact.cpp "${contact}")
    target_compile_features(${name} PRIVATE cxx_std_23)
    set_target_properties(${name} PROPERTIES CXX_SCAN_FOR_MODULES OFF)
    target_include_directories(${name} PRIVATE "${out}")
    add_test(NAME ${name} COMMAND ${name})
endfunction()
add_contact_check(light-contact)
add_contact_check(light-contact-query -DCONTACT_QUERY=1)
add_contact_check(light-contact-scheduled -DCONTACT_QUERY=1 -DRAYSYNAPSE_SCHEDULE_POINT_READS=1)
add_contact_check(light-sky-walk -DSKY_WALK=1)

# Direct sun samples on a reconstructed surface, with no graphics device.
set(sun "${CMAKE_CURRENT_BINARY_DIR}/sun-footprint-cpu.hpp")
add_custom_command(OUTPUT "${sun}"
    COMMAND "${SLANGC}" "${CMAKE_CURRENT_SOURCE_DIR}/sun-footprint.slang" -stage compute -entry checkFootprint
        -I "${root}/raysynapse/device/shaders" -target cpp -O2 -o "${sun}"
    DEPENDS sun-footprint.slang "${root}/raysynapse/device/shaders/surface.slang" VERBATIM)
add_executable(sun-footprint sun-footprint.cpp "${sun}")
target_compile_features(sun-footprint PRIVATE cxx_std_23)
set_target_properties(sun-footprint PROPERTIES CXX_SCAN_FOR_MODULES OFF)
target_include_directories(sun-footprint PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME sun-footprint COMMAND sun-footprint)
