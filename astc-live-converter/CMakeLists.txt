cmake_minimum_required(VERSION 3.21)
project(astc_live_converter LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "GEODE_SDK must point to the installed Geode SDK")
endif()

add_library(astc_live_converter SHARED src/main.cpp)
add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)

if (ANDROID)
    target_link_libraries(astc_live_converter EGL GLESv3)
endif()

setup_geode_mod(astc_live_converter)
