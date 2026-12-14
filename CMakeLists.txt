cmake_minimum_required(VERSION 3.24)
project(orderbook LANGUAGES CXX)

option(ORDERBOOK_BUILD_TESTS "Build unit tests" ON)
option(ORDERBOOK_BUILD_BENCHMARKS "Build benchmarks" ON)
option(ORDERBOOK_WERROR "Treat warnings as errors" ON)
set(ORDERBOOK_SANITIZE "" CACHE STRING "Sanitizers to enable, e.g. address,undefined")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Warnings and sanitizers apply to this project's targets only, not to fetched dependencies.
add_library(orderbook_options INTERFACE)
if(MSVC)
    target_compile_options(orderbook_options INTERFACE /W4 /permissive-)
    if(ORDERBOOK_WERROR)
        target_compile_options(orderbook_options INTERFACE /WX)
    endif()
else()
    target_compile_options(orderbook_options INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion)
    if(ORDERBOOK_WERROR)
        target_compile_options(orderbook_options INTERFACE -Werror)
    endif()
endif()
if(ORDERBOOK_SANITIZE)
    target_compile_options(orderbook_options INTERFACE -fsanitize=${ORDERBOOK_SANITIZE} -fno-omit-frame-pointer -fno-sanitize-recover=all)
    target_link_options(orderbook_options INTERFACE -fsanitize=${ORDERBOOK_SANITIZE})
endif()

add_library(orderbook
    src/Orderbook.cpp
    src/FastOrderbook.cpp
)
target_include_directories(orderbook PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(orderbook PRIVATE orderbook_options)

add_executable(orderbook_demo apps/main.cpp)
target_link_libraries(orderbook_demo PRIVATE orderbook orderbook_options)

find_package(Threads REQUIRED)
add_executable(itch_replay apps/itch_replay.cpp)
target_link_libraries(itch_replay PRIVATE orderbook orderbook_options Threads::Threads)

include(FetchContent)

if(ORDERBOOK_BUILD_TESTS)
    FetchContent_Declare(googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)

    enable_testing()
    include(GoogleTest)

    add_executable(orderbook_tests
        tests/test_orderbook.cpp
        tests/test_differential.cpp
        tests/test_order_id_map.cpp
        tests/test_itch.cpp
        tests/test_spsc_queue.cpp
    )
    target_link_libraries(orderbook_tests PRIVATE orderbook orderbook_options GTest::gtest_main Threads::Threads)
    gtest_discover_tests(orderbook_tests DISCOVERY_TIMEOUT 60)

    # Separate binary: it replaces the global operator new. Sanitizer runtimes define their own
    # operator new/delete (a duplicate-symbol link error under TSan), so skip it with sanitizers.
    if(NOT ORDERBOOK_SANITIZE)
        add_executable(orderbook_no_alloc_tests tests/test_no_alloc.cpp)
        target_link_libraries(orderbook_no_alloc_tests PRIVATE orderbook orderbook_options GTest::gtest_main)
        gtest_discover_tests(orderbook_no_alloc_tests DISCOVERY_TIMEOUT 60)
    endif()
endif()

if(ORDERBOOK_BUILD_BENCHMARKS)
    FetchContent_Declare(googlebenchmark
        URL https://github.com/google/benchmark/archive/refs/tags/v1.9.4.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_WERROR OFF CACHE BOOL "" FORCE)

    # Liquibook (header-only, pinned) as an independent open-source engine to compare against.
    FetchContent_Declare(liquibook
        URL https://github.com/enewhuis/liquibook/archive/891f39d0cfe78f8202535da75af9a6b4480eeeaa.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(googlebenchmark)
    FetchContent_GetProperties(liquibook)
    if(NOT liquibook_POPULATED)
        FetchContent_Populate(liquibook)
    endif()

    add_library(liquibook INTERFACE)
    target_include_directories(liquibook SYSTEM INTERFACE ${liquibook_SOURCE_DIR}/src)
    target_compile_definitions(liquibook INTERFACE ORDERBOOK_WITH_LIQUIBOOK)

    add_executable(orderbook_compare bench/compare.cpp)
    target_link_libraries(orderbook_compare PRIVATE orderbook orderbook_options liquibook)

    add_executable(orderbook_micro bench/micro.cpp)
    target_link_libraries(orderbook_micro PRIVATE orderbook orderbook_options liquibook benchmark::benchmark)

    if(ORDERBOOK_BUILD_TESTS)
        add_executable(liquibook_conformance_tests tests/test_liquibook_conformance.cpp)
        target_link_libraries(liquibook_conformance_tests PRIVATE orderbook orderbook_options liquibook GTest::gtest_main)
        gtest_discover_tests(liquibook_conformance_tests DISCOVERY_TIMEOUT 60)
    endif()
endif()
