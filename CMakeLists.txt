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
# ANGLE is the sole Vulkan backend for the Android GLES renderer. Do not build
# a second native Vulkan device/queue/swapchain path into the mod, including
# the experimental feature-only device (it cannot share ANGLE's private VkDevice).
list(FILTER SOURCES EXCLUDE REGEX "/src/render/(Vulkan[^/]*|FeatureVulkanRuntime)\\.cpp$")
# Falkana's EGL router and Arm ASR GLES bridge use Android-only APIs.
if (NOT ANDROID)
    list(REMOVE_ITEM SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/src/angle/FalkanaAngleRuntime.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/render/ArmAsrFfxmResourceBridge.cpp"
    )
endif()
add_library(${PROJECT_NAME} SHARED ${SOURCES})

# Arm FFXM headers are shared by the GLES adapter and Android64 ANGLE-backed Vulkan runtime.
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
    # Geometry Dash continues to issue GLES commands; the bundled ANGLE runtime
    # translates them to Vulkan. Keep Android EGL and dl for the selective router.
    if (ANDROID_PLATFORM MATCHES "android-([0-9]+)")
        set(BV_ANDROID_API_LEVEL "${CMAKE_MATCH_1}")
    elseif (CMAKE_SYSTEM_VERSION MATCHES "^[0-9]+$")
        set(BV_ANDROID_API_LEVEL "${CMAKE_SYSTEM_VERSION}")
    else()
        message(FATAL_ERROR "Unable to determine Android API level for Vulkan")
    endif()
    if (BV_ANDROID_API_LEVEL LESS 24)
        message(FATAL_ERROR "ANGLE Vulkan backend requires Android API 24 or newer")
    endif()
    if (ANDROID_ABI STREQUAL "arm64-v8a")
        # Android64 uses the official Arm ASR Vulkan backend on ANGLE's borrowed
        # VkDevice. The backend never creates its own device or swapchain.
        set(FFXM_REMOVE_ARM_ASR_VK_STANDALONE_BACKEND OFF CACHE BOOL
            "Build Arm ASR Vulkan backend for the ANGLE-owned device" FORCE)
    else()
        set(FFXM_REMOVE_ARM_ASR_VK_STANDALONE_BACKEND ON CACHE BOOL
            "Build Arm ASR API without its standalone Vulkan backend" FORCE)
    endif()
    add_subdirectory(third_party/ArmASR ${CMAKE_CURRENT_BINARY_DIR}/arm-asr)
    target_include_directories(${PROJECT_NAME} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ArmASR/include/host/backends/vk")
    if (ANDROID_ABI STREQUAL "arm64-v8a")
        # Arm ASR headers include <Volk/volk.h>; expose the pinned Volk root
        # to the main mod target as well as the Arm_ASR_backend target.
        target_include_directories(${PROJECT_NAME} PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/Khronos")
        # Volk must be selected before any Vulkan header is included (including
        # the Geode precompiled header); its function table replaces prototypes.
        target_compile_definitions(${PROJECT_NAME} PRIVATE VK_NO_PROTOTYPES=1)
        target_compile_definitions(Arm_ASR_backend PUBLIC VK_NO_PROTOTYPES=1)
        target_link_libraries(${PROJECT_NAME} EGL android dl vulkan Arm_ASR_api Arm_ASR_backend)
    else()
        target_link_libraries(${PROJECT_NAME} EGL android dl Arm_ASR_api)
    endif()
endif()

setup_geode_mod(${PROJECT_NAME})
