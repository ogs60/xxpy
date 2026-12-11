cmake_minimum_required(VERSION 3.20)
project(XiaoXiongPinyin CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Rust 核心静态库（先使用 --crate-type staticlib 构建，避免与 cdylib 导入库混淆）
set(CORE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../core")
find_library(XX_CORE_LIB
    NAMES xiaoxiong_core.lib xiaoxiong_core
    PATHS "${CORE_DIR}/target/release" "${CORE_DIR}/target/x86_64-pc-windows-msvc/release"
    NO_DEFAULT_PATH)
if(NOT XX_CORE_LIB)
    message(FATAL_ERROR "找不到 xiaoxiong_core.lib，请先构建 Rust 核心：cargo rustc --release --manifest-path ../../core/Cargo.toml --lib --crate-type staticlib")
endif()

add_library(XiaoXiongPinyin SHARED
    src/dllmain.cpp
    src/TextService.cpp
    src/CandidateWindow.cpp
    src/JsonState.cpp
    src/exports.def
    src/resource.rc)

target_include_directories(XiaoXiongPinyin PRIVATE src "${CORE_DIR}/include")
target_compile_definitions(XiaoXiongPinyin PRIVATE UNICODE _UNICODE)
# Rust staticlib 依赖的系统库
target_link_libraries(XiaoXiongPinyin PRIVATE
    "${XX_CORE_LIB}" ole32 oleaut32 uuid advapi32 gdi32 user32 shell32
    ws2_32 bcrypt userenv ntdll synchronization)
if(MSVC)
    target_compile_options(XiaoXiongPinyin PRIVATE /utf-8 /W3)
    set_property(TARGET XiaoXiongPinyin PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
