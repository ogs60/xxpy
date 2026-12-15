cmake_minimum_required(VERSION 3.16)
project(XiaoXiongPinyinFcitx5 CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Fcitx5 5.1 起（Ubuntu 24.04 自带 5.1.x）；低版本 API 不完整，故要求 5.1。
find_package(Fcitx5Core 5.1 REQUIRED)

set(CORE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../core")

# Rust 核心静态库需先构建：cargo build --release --lib（见 build.sh）。
# 注意：target/release 下同时有 .a 与 .so 两种产物，find_library 默认偏好 .so；
# 插件必须静态链接 .a，否则装到系统目录后加载不到 libxiaoxiong_core.so。
if(XX_CORE_LIB MATCHES "\\.so$")
    unset(XX_CORE_LIB CACHE)
endif()
set(_xx_saved_suffixes ${CMAKE_FIND_LIBRARY_SUFFIXES})
set(CMAKE_FIND_LIBRARY_SUFFIXES ".a")
find_library(XX_CORE_LIB
    NAMES libxiaoxiong_core xiaoxiong_core
    PATHS "${CORE_DIR}/target/release"
    NO_DEFAULT_PATH)
set(CMAKE_FIND_LIBRARY_SUFFIXES ${_xx_saved_suffixes})
if(NOT XX_CORE_LIB)
    message(FATAL_ERROR
        "找不到 libxiaoxiong_core.a，请先构建 Rust 核心："
        "cargo build --release --lib --manifest-path ${CORE_DIR}/Cargo.toml")
endif()

# 数据库目录宏：系统安装时词库装到 share/xiaoxiong，引擎按此路径兜底查找。
if(DEFINED FCITX_INSTALL_PKGDATADIR)
    set(XX_PKGDATADIR "${FCITX_INSTALL_PKGDATADIR}")
elseif(DEFINED FCITX_INSTALL_DATADIR)
    set(XX_PKGDATADIR "${FCITX_INSTALL_DATADIR}/fcitx5")
else()
    set(XX_PKGDATADIR "/usr/share/fcitx5")
endif()

# 自绘候选窗依赖：XCB 窗口 + cairo/pango 渲染 + Wayland 输出查询。
# 缺失时 CMake 明确报错（安装命令见 README）。
find_package(PkgConfig REQUIRED)
pkg_check_modules(XX_CANDIDATE_WINDOW REQUIRED
    IMPORTED_TARGET xcb xcb-randr cairo pangocairo wayland-client)

add_library(xiaoxiong SHARED
    src/XiaoXiongEngine.cpp
    src/JsonState.cpp
    src/CandidateWindow.cpp)

target_include_directories(xiaoxiong PRIVATE src "${CORE_DIR}/include")
target_compile_definitions(xiaoxiong PRIVATE
    XIAOXIONG_PKGDATADIR="${XX_PKGDATADIR}")
target_link_libraries(xiaoxiong PRIVATE
    Fcitx5::Core
    PkgConfig::XX_CANDIDATE_WINDOW
    "${XX_CORE_LIB}"
    pthread dl m)
target_compile_options(xiaoxiong PRIVATE -Wall -Wextra)

# 插件本体测试（KeyMap + JsonState 纯逻辑）：构建时顺带编译，build.sh 会运行它。
add_executable(xiaoxiong_logic_test
    tests/LogicTest.cpp
    src/JsonState.cpp)
target_include_directories(xiaoxiong_logic_test PRIVATE
    src "${CORE_DIR}/include")
target_link_libraries(xiaoxiong_logic_test PRIVATE Fcitx5::Utils)

# ---- 安装布局（系统安装，前缀 /usr，见 build.sh 的 -DCMAKE_INSTALL_PREFIX=/usr） ----
if(DEFINED FCITX_INSTALL_ADDONDIR AND FCITX_INSTALL_ADDONDIR)
    set(XX_FCITX_LIBDIR "${FCITX_INSTALL_ADDONDIR}")
elseif(DEFINED FCITX_INSTALL_LIBDIR AND FCITX_INSTALL_LIBDIR)
    set(XX_FCITX_LIBDIR "${FCITX_INSTALL_LIBDIR}/fcitx5")
else()
    set(XX_FCITX_LIBDIR "lib/fcitx5")
endif()
if(DEFINED FCITX_INSTALL_PKGDATADIR AND FCITX_INSTALL_PKGDATADIR)
    set(XX_FCITX_DATADIR "${FCITX_INSTALL_PKGDATADIR}")
elseif(DEFINED FCITX_INSTALL_DATADIR AND FCITX_INSTALL_DATADIR)
    set(XX_FCITX_DATADIR "${FCITX_INSTALL_DATADIR}/fcitx5")
else()
    set(XX_FCITX_DATADIR "share/fcitx5")
endif()

install(TARGETS xiaoxiong
    LIBRARY DESTINATION "${XX_FCITX_LIBDIR}")
install(FILES conf/xiaoxiong.addon.conf
    DESTINATION "${XX_FCITX_DATADIR}/addon"
    RENAME xiaoxiong.conf)
install(FILES conf/xiaoxiong.inputmethod.conf
    DESTINATION "${XX_FCITX_DATADIR}/inputmethod"
    RENAME xiaoxiong.conf)
install(FILES conf/fcitx-xiaoxiong.svg
    DESTINATION "share/icons/hicolor/scalable/apps")
# 仿搜狗浅色候选窗主题（在 Fcitx5 外观设置里选 XiaoXiong Sogou 启用）。
install(DIRECTORY themes/xiaoxiong-sogou
    DESTINATION "${XX_FCITX_DATADIR}/themes")
if(EXISTS "${CORE_DIR}/dicts/full.tsv")
    install(FILES "${CORE_DIR}/dicts/full.tsv"
        DESTINATION "share/xiaoxiong")
endif()
