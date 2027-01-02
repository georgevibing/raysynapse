cmake_minimum_required(VERSION 3.28)
project(FirstDraw LANGUAGES CXX)

find_package(RaySynapse CONFIG REQUIRED COMPONENTS device)
add_executable(first-draw main.cpp)
target_link_libraries(first-draw PRIVATE RaySynapse::device)
raysynapse_stage_forward(first-draw)

set(player "${CMAKE_CURRENT_BINARY_DIR}/player")
set_target_properties(first-draw PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${player}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${player}")
if(EMSCRIPTEN)
    set_target_properties(first-draw PROPERTIES SUFFIX ".js")
    target_link_options(first-draw PRIVATE --no-entry -sMODULARIZE=1 -sEXPORT_ES6=1
        -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=1048576 -sENVIRONMENT=web -sNO_EXIT_RUNTIME=1 -sEXPORTED_RUNTIME_METHODS=UTF8ToString)
    configure_file(web/index.html "${player}/index.html" COPYONLY)
    configure_file(web/start.mjs "${player}/start.mjs" COPYONLY)
else()
    if(WIN32)
        target_compile_definitions(first-draw PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    endif()
    enable_testing()
    add_test(NAME first-draw COMMAND first-draw "${CMAKE_CURRENT_BINARY_DIR}/frame.png")
endif()
