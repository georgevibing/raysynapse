cmake_minimum_required(VERSION 3.28)
project(FirstFrame LANGUAGES CXX)

option(RAYSYNAPSE_USE_PACKAGE "Link the installed RaySynapse SDK" OFF)
if(RAYSYNAPSE_USE_PACKAGE)
    find_package(RaySynapse CONFIG REQUIRED COMPONENTS render)
    set(render_target RaySynapse::render)
else()
    set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RaySynapse checkout")
    add_subdirectory("${RAYSYNAPSE_ROOT}/raysynapse" renderer)
    set(render_target RaySynapse::render)
endif()

add_executable(first-frame main.cpp)
target_link_libraries(first-frame PRIVATE ${render_target})

enable_testing()
add_test(NAME first-frame COMMAND first-frame)
set_tests_properties(first-frame PROPERTIES PASS_REGULAR_EXPRESSION "Opaque draws: 1")

# The separate planet regression uses the full repository's viewer fixture.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../model-viewer/orrery.hpp")
    add_executable(pocket-cosmos planet.cpp)
    target_link_libraries(pocket-cosmos PRIVATE ${render_target})
    add_test(NAME pocket-cosmos COMMAND pocket-cosmos)
endif()
