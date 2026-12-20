cmake_minimum_required(VERSION 3.21)
project(astc_live_converter LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "GEODE_SDK must point to the installed Geode SDK")
endif()

include(FetchContent)
set(ASTCENC_CLI OFF CACHE BOOL "" FORCE)
set(ASTCENC_UNITTEST OFF CACHE BOOL "" FORCE)
set(ASTCENC_WERROR OFF CACHE BOOL "" FORCE)
set(ASTCENC_ISA_NEON ON CACHE BOOL "" FORCE)
set(ASTCENC_ISA_NONE OFF CACHE BOOL "" FORCE)
set(ASTCENC_INVARIANCE ON CACHE BOOL "" FORCE)
FetchContent_Declare(astc_encoder
    GIT_REPOSITORY https://github.com/ARM-software/astc-encoder.git
    GIT_TAG 5.4.0
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(astc_encoder)

add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)
add_library(astc_live_converter SHARED src/main.cpp)
target_include_directories(astc_live_converter PRIVATE ${astc_encoder_SOURCE_DIR}/Source)
target_link_libraries(astc_live_converter PRIVATE astcenc-neon-static EGL GLESv3)
setup_geode_mod(astc_live_converter)
