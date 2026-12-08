cmake_minimum_required(VERSION 3.22.1)
project(xiaoxiong_jni LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CORE_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../../core/include")
set(CORE_LIB_PATH "${CMAKE_CURRENT_SOURCE_DIR}/libs/${ANDROID_ABI}/libxiaoxiong_core.a")

add_library(xiaoxiong_core STATIC IMPORTED)
set_target_properties(xiaoxiong_core PROPERTIES
    IMPORTED_LOCATION "${CORE_LIB_PATH}")

add_library(xiaoxiong_jni SHARED
    xiaoxiong_jni.cpp)

target_include_directories(xiaoxiong_jni PRIVATE "${CORE_INCLUDE_DIR}")
target_link_libraries(xiaoxiong_jni PRIVATE xiaoxiong_core log m dl)
