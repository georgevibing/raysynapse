# A program that uses RaySynapse::physics from an installed SDK. packaging/test.cmake builds and runs it.
cmake_minimum_required(VERSION 3.28)
project(Drop LANGUAGES CXX)
find_package(RaySynapse CONFIG REQUIRED COMPONENTS physics)
add_executable(drop main.cpp)
target_link_libraries(drop PRIVATE RaySynapse::physics)
enable_testing()
add_test(NAME drop COMMAND drop)
