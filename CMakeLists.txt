cmake_minimum_required(VERSION 3.14)
project(mutex_benchmarks CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)

add_executable(mutex_bench main.cpp)
target_link_libraries(mutex_bench PRIVATE Threads::Threads)
