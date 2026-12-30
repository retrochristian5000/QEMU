# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.15)
project(whp_unicorn_reference C)

if(NOT DEFINED UNICORN_SOURCE_DIR)
    message(FATAL_ERROR "Set UNICORN_SOURCE_DIR to the pinned source checkout")
endif()
set(UNICORN_ARCH x86 CACHE STRING "Reference guest architecture" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(UNICORN_LEGACY_STATIC_ARCHIVE OFF CACHE BOOL "" FORCE)
set(UNICORN_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(UNICORN_INSTALL OFF CACHE BOOL "" FORCE)
set(UNICORN_FUZZ OFF CACHE BOOL "" FORCE)
add_subdirectory("${UNICORN_SOURCE_DIR}" unicorn-build EXCLUDE_FROM_ALL)

add_executable(unicorn-reference reference.c)
target_compile_features(unicorn-reference PRIVATE c_std_11)
target_link_libraries(unicorn-reference PRIVATE unicorn)
