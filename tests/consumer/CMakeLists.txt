# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.21)
set(CONSUMER_LANGUAGES "C;CXX" CACHE STRING "Languages to test with the installed package")
project(pio_sim_consumer LANGUAGES ${CONSUMER_LANGUAGES})

find_package(pio_sim 0.6 CONFIG REQUIRED)

# Keep negative lookups separate so they cannot clear the cached pio_sim_DIR.
function(expect_incompatible version)
    find_package(probe "${version}" ${ARGN} CONFIG QUIET NAMES pio_sim
                 PATHS "${pio_sim_DIR}" NO_DEFAULT_PATH)
    if(probe_FOUND OR NOT pio_sim_CONFIG IN_LIST probe_CONSIDERED_CONFIGS)
        message(FATAL_ERROR "Expected ${pio_sim_CONFIG} to reject pio_sim ${version} ${ARGN}")
    endif()
endfunction()

expect_incompatible(0.2.2)
expect_incompatible(0.2.2 EXACT)
expect_incompatible(0.3.0)
expect_incompatible(0.3.0 EXACT)
expect_incompatible(0.4.0)
expect_incompatible(0.4.0 EXACT)
expect_incompatible(0.5.0)
expect_incompatible(0.5.0 EXACT)
math(EXPR next_patch "${pio_sim_VERSION_PATCH} + 1")
expect_incompatible("${pio_sim_VERSION_MAJOR}.${pio_sim_VERSION_MINOR}.${next_patch}")

if(CMAKE_C_COMPILER_LOADED)
    add_executable(consumer main.c)
    target_compile_features(consumer PRIVATE c_std_11)
    target_link_libraries(consumer PRIVATE pio_sim::pio_sim)
endif()

if(CMAKE_CXX_COMPILER_LOADED)
    add_executable(consumer_cpp main.cpp)
    target_compile_features(consumer_cpp PRIVATE cxx_std_17)
    target_link_libraries(consumer_cpp PRIVATE pio_sim::pio_sim)
endif()
