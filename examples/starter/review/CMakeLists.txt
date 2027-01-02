cmake_minimum_required(VERSION 3.28)
project(StarterReload LANGUAGES CXX)

# Build the pack reader and animation player. No device, shaders or other tests.
set(BUILD_TESTING OFF)
set(RAYSYNAPSE_BUILD_ASSETS ON)
set(RAYSYNAPSE_BUILD_ANIMATION ON)
add_subdirectory("../../../raysynapse" raysynapse)

add_executable(starter-reload reload.cpp)
target_include_directories(starter-reload PRIVATE "../template")
target_link_libraries(starter-reload PRIVATE RaySynapse::stage)
if(MSVC)
    target_compile_options(starter-reload PRIVATE /W4 /WX /utf-8 /permissive-)
endif()
