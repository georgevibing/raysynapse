cmake_minimum_required(VERSION 3.28)
project(LightSelection LANGUAGES CXX)

set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RaySynapse checkout")
add_subdirectory("${RAYSYNAPSE_ROOT}/raysynapse" renderer)

add_executable(light-selection main.cpp)
target_link_libraries(light-selection PRIVATE RaySynapse::render)

enable_testing()
add_test(NAME light-selection COMMAND light-selection)
