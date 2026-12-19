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
# This mod targets native OpenGL ES. Exclude abandoned Vulkan runtime/resource-manager code.
list(FILTER SOURCES EXCLUDE REGEX "/src/render/(Vulkan[^/]*|FeatureVulkanRuntime|UnifiedVulkanResourceManager)\\.(cpp|hpp)$")
# Falkana's EGL router and Arm ASR GLES bridge use Android-only APIs.
if (NOT ANDROID)
    list(REMOVE_ITEM SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/src/angle/FalkanaAngleRuntime.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/render/ArmAsrFfxmResourceBridge.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/render/FeatureVulkanRuntime.cpp"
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
    # Native GLES path: no ANGLE runtime, Vulkan device, or Vulkan loader dependency.
    # Patch the pinned FSR2 auto-exposure UAV before configuring Arm ASR:
    # store its two scalar values in adjacent R32F texels for GLES image access.
    find_package(Python3 COMPONENTS Interpreter REQUIRED)

    # Embed the pinned upstream GLSL translation units into the mod. Runtime
    # pipeline creation can then resolve shader text without filesystem I/O.
    set(ARM_ASR_GLES_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/arm_asr_gles")
    set(ARM_ASR_GLES_SHADER_HEADER "${ARM_ASR_GLES_GENERATED_DIR}/ArmAsrGlesShaderSources.generated.hpp")
    add_custom_command(
        OUTPUT "${ARM_ASR_GLES_SHADER_HEADER}"
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/arm_asr_gles/generate_shader_sources.py
            --repo-root ${CMAKE_CURRENT_SOURCE_DIR}
            --output "${ARM_ASR_GLES_SHADER_HEADER}"
        DEPENDS
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/arm_asr_gles/generate_shader_sources.py
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/arm_asr_gles/expand_shader_includes.py
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        VERBATIM
    )
    target_sources(${PROJECT_NAME} PRIVATE "${ARM_ASR_GLES_SHADER_HEADER}")
    target_include_directories(${PROJECT_NAME} PRIVATE "${ARM_ASR_GLES_GENERATED_DIR}")
    execute_process(
        COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/arm_asr_gles/apply_gles_format_workarounds.py
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        RESULT_VARIABLE ARM_ASR_GLES_PATCH_RESULT
    )
    if (NOT ARM_ASR_GLES_PATCH_RESULT EQUAL 0)
        message(FATAL_ERROR "Failed to apply Arm ASR GLES format workarounds")
    endif()

    set(FFXM_REMOVE_ARM_ASR_VK_STANDALONE_BACKEND ON CACHE BOOL
        "Build Arm ASR API without its standalone Vulkan backend" FORCE)
    add_subdirectory(third_party/ArmASR ${CMAKE_CURRENT_BINARY_DIR}/arm-asr)

    # Arm's shared permutation accessor contains the authoritative FFXM
    # resource-binding metadata (SRV/UAV/CB names and slots). The GLES backend
    # uses this metadata only; it never consumes the Vulkan/SPIR-V bytecode.
    # Keep the upstream accessor sources in the existing API target so the
    # custom backend can resolve exact pass/permutation layouts.
    target_sources(Arm_ASR_api PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ArmASR/src/backends/shared/ffxm_shader_blobs.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ArmASR/src/backends/shared/blob_accessors/ffxm_fsr2_shaderblobs.cpp"
    )
    target_include_directories(${PROJECT_NAME} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ArmASR/src/backends/shared"
    )
    target_include_directories(Arm_ASR_api PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ArmASR/src/components"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ArmASR/src/backends/shared"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ArmASR/src/backends/shared/blob_accessors"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/ArmASR/src/backends/shared/blob_accessors/prebuilt_shaders"
    )
    target_compile_definitions(Arm_ASR_api PRIVATE FFXM_FSR=1)
    target_link_libraries(${PROJECT_NAME} EGL android dl Arm_ASR_api)
endif()

setup_geode_mod(${PROJECT_NAME})
