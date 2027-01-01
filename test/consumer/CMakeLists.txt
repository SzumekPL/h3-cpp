# Uses the installed package the way other projects will. CI: cmake --install, then build and run this.
cmake_minimum_required(VERSION 3.24)
project(h3_cpp_consumer LANGUAGES CXX)

find_package(h3_cpp CONFIG REQUIRED)
add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE h3_cpp::h3_cpp)

enable_testing()
add_test(NAME consumer COMMAND consumer)
