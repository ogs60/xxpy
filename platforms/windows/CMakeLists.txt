cmake_minimum_required(VERSION 3.20)
project(XiaoXiongPinyin CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 按目标架构定位 Rust 核心静态库（支持 x64 与 x86 32位）
set(CORE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../core")
if(CMAKE_SIZEOF_VOID_P EQUAL 4)
    set(RUST_TARGET_PATHS
        "${CORE_DIR}/target/i686-pc-windows-msvc/release")
else()
    set(RUST_TARGET_PATHS
        "${CORE_DIR}/target/x86_64-pc-windows-msvc/release"
        "${CORE_DIR}/target/release")
endif()

find_library(XX_CORE_LIB
    NAMES xiaoxiong_core.lib xiaoxiong_core
    PATHS ${RUST_TARGET_PATHS}
    NO_DEFAULT_PATH)
if(NOT XX_CORE_LIB)
    message(FATAL_ERROR "找不到对应架构的 xiaoxiong_core.lib（搜索路径：${RUST_TARGET_PATHS}），请先使用 cargo rustc --release --target <x86_64|i686>-pc-windows-msvc --lib --crate-type staticlib 构建")
endif()

add_library(XiaoXiongPinyin SHARED
    src/dllmain.cpp
    src/TextService.cpp
    src/CandidateWindow.cpp
    src/LangBarButton.cpp
    src/JsonState.cpp
    src/exports.def
    src/resource.rc)

target_include_directories(XiaoXiongPinyin PRIVATE src "${CORE_DIR}/include")
target_compile_definitions(XiaoXiongPinyin PRIVATE UNICODE _UNICODE)
# Rust staticlib 与 TSF/Win32 依赖的系统库
target_link_libraries(XiaoXiongPinyin PRIVATE
    "${XX_CORE_LIB}" ole32 oleaut32 uuid advapi32 gdi32 user32 shell32
    ws2_32 bcrypt userenv ntdll synchronization)
if(MSVC)
    target_compile_options(XiaoXiongPinyin PRIVATE /utf-8 /W3)
    set_property(TARGET XiaoXiongPinyin PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
