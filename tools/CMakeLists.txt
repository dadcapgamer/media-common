# LiveArea art renderer (desktop only): see make_livearea.sh
cmake_minimum_required(VERSION 3.16)
project(mc_livearea C)
set(ASTRO_DESKTOP ON CACHE BOOL "" FORCE)
set(ASTRO_GALLERY OFF CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../astro astro)
add_executable(mc_livearea livearea.c)
target_link_libraries(mc_livearea astro)
