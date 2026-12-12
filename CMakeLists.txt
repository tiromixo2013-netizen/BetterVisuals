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
# The Vulkan runtime and Falkana ANGLE handoff are Android-only.
# The Arm ASR GLES bridge also depends on Android EGL and is not part of
# desktop/iOS builds; keep those targets focused on their existing renderers.
if (NOT ANDROID)
    list(REMOVE_ITEM SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/src/render/VulkanRuntime.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/render/VulkanImage.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/angle/FalkanaAngleRuntime.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/render/ArmAsrFfxmResourceBridge.cpp"
    )
    list(FILTER SOURCES EXCLUDE REGEX "/src/render/ArmAsrGles[^/]*\\.cpp$")
endif()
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
    # Keep the existing GLES path intact during migration. The native Vulkan
    # runtime is introduced independently; Arm ASR's official Vulkan backend
    # will be enabled after its shader compiler and Volk dependencies are pinned.
    # Vulkan is part of the Android NDK public platform libraries from API 24 onward.
    if (ANDROID_PLATFORM MATCHES "android-([0-9]+)")
        set(BV_ANDROID_API_LEVEL "${CMAKE_MATCH_1}")
    elseif (CMAKE_SYSTEM_VERSION MATCHES "^[0-9]+$")
        set(BV_ANDROID_API_LEVEL "${CMAKE_SYSTEM_VERSION}")
    else()
        message(FATAL_ERROR "Unable to determine Android API level for Vulkan")
    endif()
    if (BV_ANDROID_API_LEVEL LESS 24)
        message(FATAL_ERROR "BetterVisuals native Vulkan backend requires Android API 24 or newer")
    endif()
    find_library(VULKAN_LIBRARY NAMES vulkan REQUIRED)
    set(FFXM_REMOVE_ARM_ASR_VK_STANDALONE_BACKEND ON CACHE BOOL
        "Build Arm ASR API only during native Vulkan backend bring-up" FORCE)
    add_subdirectory(third_party/ArmASR ${CMAKE_CURRENT_BINARY_DIR}/arm-asr)
    target_link_libraries(${PROJECT_NAME} EGL android dl ${VULKAN_LIBRARY} Arm_ASR_api)
endif()

setup_geode_mod(${PROJECT_NAME})
