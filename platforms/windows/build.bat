@echo off
chcp 65001 >nul
rem XiaoXiong Pinyin Windows TSF dual-arch (x64 + x86) build script
setlocal
cd /d %~dp0

set RUSTFLAGS=-C target-feature=+crt-static

echo ==^> 1. 构建 Rust 核心静态库 (x64: x86_64-pc-windows-msvc)...
del /q ..\..\core\target\x86_64-pc-windows-msvc\release\xiaoxiong_core.* 2>nul
cargo rustc --release --target x86_64-pc-windows-msvc --manifest-path ..\..\core\Cargo.toml --lib --crate-type staticlib
if errorlevel 1 goto :fail

echo ==^> 2. 构建 Rust 核心静态库 (x86: i686-pc-windows-msvc)...
del /q ..\..\core\target\i686-pc-windows-msvc\release\xiaoxiong_core.* 2>nul
cargo rustc --release --target i686-pc-windows-msvc --manifest-path ..\..\core\Cargo.toml --lib --crate-type staticlib
if errorlevel 1 goto :fail

echo ==^> 3. 编译 x64 TSF 外壳 DLL...
cmake -S . -B build-x64 -A x64
if errorlevel 1 goto :fail
cmake --build build-x64 --config Release
if errorlevel 1 goto :fail

echo ==^> 4. 编译 x86 (32位) TSF 外壳 DLL...
cmake -S . -B build-x86 -A Win32
if errorlevel 1 goto :fail
cmake --build build-x86 --config Release
if errorlevel 1 goto :fail

echo.
echo 构建完成:
echo   x64: build-x64\Release\XiaoXiongPinyin.dll
echo   x86: build-x86\Release\XiaoXiongPinyin.dll
echo 完整词库 core\dicts\full.tsv（若存在）会由 install.bat 自动复制到安装目录。
exit /b 0

:fail
echo 构建失败，请检查上方报错（若缺少 32 位 Rust 目标请运行：rustup target add i686-pc-windows-msvc）。
exit /b 1
