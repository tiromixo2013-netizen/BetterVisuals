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

# Vulkan feature execution belongs inside ANGLE's Vulkan backend. The mod must
# never create a second VkInstance/VkDevice/VkQueue or submit work independently.
# The compute backend below uses GLES entry points only after the private
# handshake confirms ANGLE ContextVk owns the current context. No mod-side
# Vulkan instance, device, queue, command pool or submission path is permitted.
list(FILTER SOURCES EXCLUDE REGEX "/src/render/FeatureVulkanRuntime\\.cpp$")
list(FILTER SOURCES EXCLUDE REGEX "/src/render/ArmAsrGles[^/]*\\.cpp$")
list(FILTER SOURCES EXCLUDE REGEX "/src/render/ArmAsrFfxmResourceBridge\\.cpp$")
list(FILTER SOURCES EXCLUDE REGEX "/src/render/Vulkan[^/]*\\.cpp$")
# Falkana's EGL router uses Android-only APIs.
if (NOT ANDROID)
    # This capability symbol is referenced by shared backend code on desktop
    # builds. Compile a non-Android stub so non-Android linkers never see an
    # unresolved GLES probe; the real probe remains Android-only.
    list(APPEND SOURCES "${CMAKE_CURRENT_SOURCE_DIR}/src/render/ArmAsrGlesCapabilities.cpp")
    list(REMOVE_ITEM SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/src/angle/FalkanaAngleRuntime.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/angle/FalkanaAngleComputeBackend.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/render/ArmAsrFfxmResourceBridge.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/render/FeatureVulkanRuntime.cpp"
    )
    list(FILTER SOURCES EXCLUDE REGEX "/src/render/ArmAsrGles[^/]*\\.cpp$")
endif()
add_library(${PROJECT_NAME} SHARED ${SOURCES})

# Arm ASR public API headers are retained for the upcoming ANGLE-owned Vulkan
# tight-integration backend. No GLES ASR backend is compiled.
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
    set(FFXM_REMOVE_ARM_ASR_VK_STANDALONE_BACKEND ON CACHE BOOL
        "Build Arm ASR API without its standalone Vulkan backend" FORCE)
    add_subdirectory(third_party/ArmASR ${CMAKE_CURRENT_BINARY_DIR}/arm-asr)
    target_link_libraries(${PROJECT_NAME} EGL android dl Arm_ASR_api)
endif()

setup_geode_mod(${PROJECT_NAME})
