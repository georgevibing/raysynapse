cmake_minimum_required(VERSION 3.28)
project(FirstFrame LANGUAGES CXX)

set(RAYSYNAPSE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." CACHE PATH "RaySynapse checkout")
add_subdirectory("${RAYSYNAPSE_ROOT}/engine" renderer)

add_executable(first-frame main.cpp)
target_link_libraries(first-frame PRIVATE engine::render)

add_executable(pocket-cosmos planet.cpp)
target_link_libraries(pocket-cosmos PRIVATE engine::render)
enable_testing()
add_test(NAME pocket-cosmos COMMAND pocket-cosmos)
