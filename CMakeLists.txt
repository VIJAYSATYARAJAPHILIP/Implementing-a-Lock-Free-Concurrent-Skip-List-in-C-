cmake_minimum_required(VERSION 3.16)
project(concurrent_lockfree_skiplist CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

add_library(skiplist_headers INTERFACE)
target_include_directories(skiplist_headers INTERFACE ${CMAKE_SOURCE_DIR}/include)

find_package(Threads REQUIRED)

enable_testing()

add_executable(test_sequential tests/test_sequential.cpp)
target_link_libraries(test_sequential PRIVATE skiplist_headers)
add_test(NAME test_sequential COMMAND test_sequential)

add_executable(test_lockfree_basic tests/test_lockfree_basic.cpp)
target_link_libraries(test_lockfree_basic PRIVATE skiplist_headers Threads::Threads)
add_test(NAME test_lockfree_basic COMMAND test_lockfree_basic)

add_executable(test_concurrent_stress tests/test_concurrent_stress.cpp)
target_link_libraries(test_concurrent_stress PRIVATE skiplist_headers Threads::Threads)
add_test(NAME test_concurrent_stress COMMAND test_concurrent_stress)

add_executable(test_memory_safety tests/test_memory_safety.cpp)
target_link_libraries(test_memory_safety PRIVATE skiplist_headers Threads::Threads)
add_test(NAME test_memory_safety COMMAND test_memory_safety)

# not wired up as a ctest test on purpose: this measures performance, it
# does not pass or fail. run the built executable directly from the repo
# root so its relative "results/..." output path resolves correctly.
add_executable(benchmark_main bench/benchmark_main.cpp)
target_include_directories(benchmark_main PRIVATE ${CMAKE_SOURCE_DIR}/bench)
target_link_libraries(benchmark_main PRIVATE skiplist_headers Threads::Threads)
