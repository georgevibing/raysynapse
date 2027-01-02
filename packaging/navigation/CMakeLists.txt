# A program that uses RaySynapse::navigation from an installed SDK. packaging/test.cmake builds and runs it.
cmake_minimum_required(VERSION 3.28)
project(NavigationConsumer LANGUAGES CXX)
find_package(RaySynapse CONFIG REQUIRED COMPONENTS navigation)
add_executable(navigation-consumer main.cpp)
target_link_libraries(navigation-consumer PRIVATE RaySynapse::navigation)
enable_testing()
add_test(NAME navigation-consumer COMMAND navigation-consumer)
