cmake_minimum_required(VERSION 3.21)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if ("${CMAKE_SYSTEM_NAME}" STREQUAL "iOS" OR IOS)
    set(CMAKE_OSX_ARCHITECTURES "arm64")
else()
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64")
endif()
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

project(bettervisuals)

file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS src/*.cpp)
add_library(${PROJECT_NAME} SHARED ${SOURCES})

# Arm ASR public headers are consumed by the GLES tight-integration backend.
target_include_directories(${PROJECT_NAME} PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ArmASR/include"
)

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "Unable to find Geode SDK! Please define GEODE_SDK environment variable to point to Geode")
else()
    message(STATUS "Found Geode: $ENV{GEODE_SDK}")
endif()

add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)

if (ANDROID)
    # Build Arm's original FFXM/ASR API without its Vulkan-only standalone backend.
    # BetterVisuals supplies the GLES 3.2 tight-integration backend.
    set(FFXM_REMOVE_ARM_ASR_VK_STANDALONE_BACKEND ON CACHE BOOL
        "Build Arm ASR API only; use BetterVisuals GLES backend" FORCE)
    add_subdirectory(third_party/ArmASR ${CMAKE_CURRENT_BINARY_DIR}/arm-asr)
    target_link_libraries(${PROJECT_NAME} EGL Arm_ASR_api)
    target_link_libraries(${PROJECT_NAME} android)
endif()

setup_geode_mod(${PROJECT_NAME})
