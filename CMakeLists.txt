cmake_minimum_required(VERSION 3.16)
project(lob_matching_engine VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Default to Release if not specified
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(LOB_ENABLE_ASAN "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(LOB_ENABLE_TSAN "Enable ThreadSanitizer (mutually exclusive with ASAN)" OFF)
option(LOB_BUILD_TESTS "Build unit tests" ON)

if(LOB_ENABLE_ASAN AND LOB_ENABLE_TSAN)
    message(FATAL_ERROR "LOB_ENABLE_ASAN and LOB_ENABLE_TSAN cannot be enabled simultaneously.")
endif()

# Compiler warning & optimization interface target
add_library(lob_compile_options INTERFACE)
target_compile_options(lob_compile_options INTERFACE
    $<$<CONFIG:Release>:-O3 -march=native -DNDEBUG>
    $<$<CONFIG:Debug>:-O1 -g -Wall -Wextra -Wpedantic>
    $<$<CONFIG:RelWithDebInfo>:-O2 -g -Wall -Wextra -Wpedantic>
)

if(LOB_ENABLE_ASAN)
    target_compile_options(lob_compile_options INTERFACE -O1 -g -Wall -Wextra -Wpedantic -fno-omit-frame-pointer -fsanitize=address,undefined)
    target_link_options(lob_compile_options INTERFACE -fsanitize=address,undefined)
endif()

if(LOB_ENABLE_TSAN)
    target_compile_options(lob_compile_options INTERFACE -O1 -g -Wall -Wextra -Wpedantic -fno-omit-frame-pointer -fsanitize=thread)
    target_link_options(lob_compile_options INTERFACE -fsanitize=thread)
endif()

# Core matching engine library
add_library(lob_core STATIC
    src/core/OrderBook.cpp
)
target_include_directories(lob_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(lob_core PUBLIC lob_compile_options)

# Unit Tests
if(LOB_BUILD_TESTS)
    enable_testing()

    find_package(GTest QUIET)
    if(NOT GTest_FOUND)
        include(FetchContent)
        FetchContent_Declare(
            googletest
            GIT_REPOSITORY https://github.com/google/googletest.git
            GIT_TAG v1.14.0
        )
        set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
        FetchContent_MakeAvailable(googletest)
    endif()

    add_executable(test_order_book
        tests/test_order_book.cpp
    )
    target_link_libraries(test_order_book PRIVATE
        lob_core
        GTest::gtest_main
    )

    include(GoogleTest)
    gtest_discover_tests(test_order_book)
endif()
