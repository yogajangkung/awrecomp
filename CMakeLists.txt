# awrecomp - ReXGlue Recompiled Project (PC bring-up)
cmake_minimum_required(VERSION 3.25)
project(awrecomp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# PC test backend: Vulkan (Xenos GPU plugin).
set(REXGLUE_USE_D3D12 OFF CACHE BOOL "PC test uses Vulkan" FORCE)
set(REXGLUE_USE_VULKAN ON CACHE BOOL "PC test uses Vulkan" FORCE)
set(REXGLUE_ENABLE_TRACY OFF CACHE BOOL "No profiler dependency" FORCE)
set(REXGLUE_ENABLE_FIDELITYFX OFF CACHE BOOL "Initial bring-up" FORCE)
set(REXGLUE_BUILD_TESTS OFF CACHE BOOL "Build the game target only" FORCE)

include(generated/rexglue.cmake)

set(AWRECOMP_SOURCES
    src/main.cpp
)

if(WIN32)
    add_executable(awrecomp WIN32 ${AWRECOMP_SOURCES})
else()
    add_executable(awrecomp ${AWRECOMP_SOURCES})
endif()

rexglue_setup_target(awrecomp GPU_PLUGINS xenos)
