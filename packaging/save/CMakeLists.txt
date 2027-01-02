# A program that uses RaySynapse::save from an installed SDK. packaging/test.cmake builds and runs it.
cmake_minimum_required(VERSION 3.28)
project(SaveConsumer LANGUAGES CXX)
find_package(RaySynapse CONFIG REQUIRED COMPONENTS save)
add_executable(save-consumer main.cpp)
target_link_libraries(save-consumer PRIVATE RaySynapse::save)
enable_testing()
add_test(NAME save-consumer COMMAND save-consumer)
