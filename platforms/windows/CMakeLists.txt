cmake_minimum_required(VERSION 3.20)
project(XiaoXiongPinyin CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CORE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../core")

# 仅在 64 位构建时默认编译独立后台服务 XiaoXiongServer.exe；32 位仅编译极简 TSF DLL
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    option(XX_BUILD_SERVER "Build XiaoXiongServer.exe (x64 engine & UI host)" ON)
else()
    option(XX_BUILD_SERVER "Build XiaoXiongServer.exe (x64 engine & UI host)" OFF)
endif()

# ---------- 1. 极简 TSF 外壳 DLL（x64 / x86，不链接 Rust 核心） ----------
add_library(XiaoXiongPinyin SHARED
    src/dllmain.cpp
    src/TextService.cpp
    src/TextServiceComposition.cpp
    src/TextServiceKeys.cpp
    src/TextServiceHelpers.cpp
    src/LangBarButton.cpp
    src/JsonState.cpp
    src/PipeClient.cpp
    src/exports.def
    src/resource.rc)

target_include_directories(XiaoXiongPinyin PRIVATE src "${CORE_DIR}/include")
target_compile_definitions(XiaoXiongPinyin PRIVATE UNICODE _UNICODE)
target_link_libraries(XiaoXiongPinyin PRIVATE
    ole32 oleaut32 uuid advapi32 gdi32 user32)
if(MSVC)
    target_compile_options(XiaoXiongPinyin PRIVATE /utf-8 /W3)
    set_property(TARGET XiaoXiongPinyin PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# ---------- 2. 独立后台服务与 UI 进程 XiaoXiongServer.exe（独占链接 Rust 核心） ----------
if(XX_BUILD_SERVER)
    find_library(XX_CORE_LIB
        NAMES xiaoxiong_core.lib xiaoxiong_core
        PATHS
            "${CORE_DIR}/target/x86_64-pc-windows-msvc/release"
            "${CORE_DIR}/target/release"
        NO_DEFAULT_PATH)
    if(NOT XX_CORE_LIB)
        message(FATAL_ERROR "找不到 x64 xiaoxiong_core.lib，请先构建 Rust 核心：cargo rustc --release --target x86_64-pc-windows-msvc --manifest-path ../../core/Cargo.toml --lib --crate-type staticlib")
    endif()

    add_executable(XiaoXiongServer WIN32
        src/ServerMain.cpp
        src/CandidateWindow.cpp
        src/JsonState.cpp
        src/resource.rc)

    target_include_directories(XiaoXiongServer PRIVATE src "${CORE_DIR}/include")
    target_compile_definitions(XiaoXiongServer PRIVATE UNICODE _UNICODE)
    target_link_libraries(XiaoXiongServer PRIVATE
        "${XX_CORE_LIB}" ole32 advapi32 gdi32 user32 shell32
        ws2_32 bcrypt userenv ntdll synchronization)
    if(MSVC)
        target_compile_options(XiaoXiongServer PRIVATE /utf-8 /W3)
        set_property(TARGET XiaoXiongServer PROPERTY
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
endif()
