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

# ANGLE owns the only Vulkan instance/device/queues used by the game renderer.
# Native Vulkan feature code must be integrated inside ANGLE; the Geode mod
# must not create a second Vulkan device or submit work independently.
list(FILTER SOURCES EXCLUDE REGEX "/src/render/Vulkan[^/]*\\.cpp$")
list(REMOVE_ITEM SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/render/FeatureVulkanRuntime.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/render/ArmAsrFfxmResourceBridge.cpp"
)
list(FILTER SOURCES EXCLUDE REGEX "/src/render/ArmAsrGles[^/]*\\.cpp$")

if (NOT ANDROID)
    list(REMOVE_ITEM SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/src/angle/FalkanaAngleRuntime.cpp"
    )
endif()

add_library(${PROJECT_NAME} SHARED ${SOURCES})

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "Unable to find Geode SDK! Please define GEODE_SDK environment variable to point to Geode")
else()
    message(STATUS "Found Geode: $ENV{GEODE_SDK}")
endif()

add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)

if (ANDROID)
    # Geometry Dash uses GLES through ANGLE. The mod links no Vulkan loader
    # and does not own Vulkan objects; Arm ASR Vulkan is built into ANGLE.
    if (ANDROID_PLATFORM MATCHES "android-([0-9]+)")
        set(BV_ANDROID_API_LEVEL "${CMAKE_MATCH_1}")
    elseif (CMAKE_SYSTEM_VERSION MATCHES "^[0-9]+$")
        set(BV_ANDROID_API_LEVEL "${CMAKE_SYSTEM_VERSION}")
    else()
        message(FATAL_ERROR "Unable to determine Android API level for ANGLE")
    endif()
    if (BV_ANDROID_API_LEVEL LESS 24)
        message(FATAL_ERROR "ANGLE Vulkan backend requires Android API 24 or newer")
    endif()
    target_link_libraries(${PROJECT_NAME} EGL android dl)
endif()

setup_geode_mod(${PROJECT_NAME})
