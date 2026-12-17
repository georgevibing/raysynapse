cmake_minimum_required(VERSION 3.28)
project(WorldFlights LANGUAGES CXX)
if(NOT EMSCRIPTEN)
    message(FATAL_ERROR "Configure the WebGPU flights with emcmake cmake")
endif()
add_subdirectory("../../engine" renderer)
add_executable(flight frame.cpp)
target_link_libraries(flight PRIVATE engine::render)
set_target_properties(flight PROPERTIES SUFFIX ".mjs")
target_link_options(flight PRIVATE --no-entry -sMODULARIZE=1 -sEXPORT_ES6=1
    -sENVIRONMENT=web -sFILESYSTEM=0 -sEXPORTED_FUNCTIONS=_prepare
    -sEXPORTED_RUNTIME_METHODS=HEAPU8)
