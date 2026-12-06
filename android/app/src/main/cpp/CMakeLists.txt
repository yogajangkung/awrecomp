cmake_minimum_required(VERSION 3.25)
project(awrecomp_android LANGUAGES C CXX)

get_filename_component(AWRECOMP_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../../.." ABSOLUTE)
set(REXSDK_DIR "${AWRECOMP_ROOT}/toolchain/nfsmw-android/sdk" CACHE PATH "ReXGlue Android SDK" FORCE)
set(REXGLUE_USE_D3D12 OFF CACHE BOOL "Android uses Vulkan" FORCE)
set(REXGLUE_USE_VULKAN ON CACHE BOOL "Android uses Vulkan" FORCE)
set(REXGLUE_ENABLE_TRACY OFF CACHE BOOL "No Tracy on Android" FORCE)
set(REXGLUE_ENABLE_FIDELITYFX OFF CACHE BOOL "Initial bring-up" FORCE)
set(REXGLUE_BUILD_TESTS OFF CACHE BOOL "Game target only" FORCE)
set(REXGLUE_VERSION_OVERRIDE "0.10.0-dev.android" CACHE STRING "ReXGlue Android SDK version" FORCE)
set(REXGLUE_RECOMP_DEBUG_INFO "none" CACHE STRING "Omit debug tables" FORCE)
set(SDL_SHARED ON CACHE BOOL "SDLActivity loads libSDL3.so" FORCE)
set(SDL_STATIC OFF CACHE BOOL "Use shared SDL" FORCE)

# aw-nr: native renderer code, compiled only in the "nr" app flavor (SDK and game alike).
option(AW_NR "Build the aw-nr native renderer app" OFF)
if(AW_NR)
    add_compile_definitions(AW_NR=1)
endif()

add_subdirectory("${REXSDK_DIR}" rexglue-sdk)

include("${AWRECOMP_ROOT}/generated/default/sources.cmake")

add_library(awrecomp SHARED
    "${AWRECOMP_ROOT}/src/main.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/android_touch.cpp"
    ${GENERATED_SOURCES}
)
set_target_properties(awrecomp PROPERTIES OUTPUT_NAME main)
# Recompiled functions are weak (hookable) and exported, so each guest call went
# through the PLT. Bind them inside the library; hooks still win at link time.
target_link_options(awrecomp PRIVATE "-Wl,-z,max-page-size=16384" "-Wl,-Bsymbolic-functions")

target_include_directories(awrecomp PRIVATE
    "${AWRECOMP_ROOT}"
    "${AWRECOMP_ROOT}/src"
    "${AWRECOMP_ROOT}/generated/default"
)
target_link_libraries(awrecomp PRIVATE rex::runtime)
rexglue_configure_target(awrecomp GPU_PLUGINS xenos)

# The SDK's SDL entry looks up this identifier via WindowedApp::GetCreator().
target_compile_definitions(awrecomp PRIVATE REXGLUE_ANDROID_APP_ID="awrecomp")

# rexruntime links imgui PRIVATE, so its include dirs do not propagate here.
if(TARGET imgui)
    target_include_directories(awrecomp PRIVATE
        $<TARGET_PROPERTY:imgui,INTERFACE_INCLUDE_DIRECTORIES>)
endif()

if(TARGET SDL3-shared)
    set_target_properties(SDL3-shared PROPERTIES
        OUTPUT_NAME SDL3
        DEBUG_POSTFIX ""
        RELEASE_POSTFIX ""
        RELWITHDEBINFO_POSTFIX ""
        MINSIZEREL_POSTFIX "")
endif()
