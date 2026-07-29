cmake_minimum_required(VERSION 3.16)
project(concurrent_lockfree_skiplist CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

add_library(skiplist_headers INTERFACE)
target_include_directories(skiplist_headers INTERFACE ${CMAKE_SOURCE_DIR}/include)

enable_testing()

add_executable(test_sequential tests/test_sequential.cpp)
target_link_libraries(test_sequential PRIVATE skiplist_headers)
add_test(NAME test_sequential COMMAND test_sequential)
