# SPDX-License-Identifier: MIT
# packaging/native.cmake copies this project and examples/installed/main.cpp into an empty directory.
cmake_minimum_required(VERSION 3.28)
project(SourceDraw LANGUAGES CXX)

find_package(glm CONFIG REQUIRED)
set(RAYSYNAPSE_BUILD_DEVICE ON)
add_subdirectory("${RAYSYNAPSE_ROOT}/raysynapse" renderer)
add_executable(first-draw main.cpp)
target_compile_definitions(first-draw PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(first-draw PRIVATE RaySynapse::device)
raysynapse_stage_forward(first-draw)
set_target_properties(first-draw PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/player")

enable_testing()
add_test(NAME first-draw COMMAND first-draw "${CMAKE_CURRENT_BINARY_DIR}/frame.png")
