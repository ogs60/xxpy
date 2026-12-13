@echo off
chcp 65001 >nul
rem XiaoXiong Pinyin Windows build script:
rem   - XiaoXiongServer.exe (x64, links Rust core + hosts CandidateWindow)
rem   - XiaoXiongPinyin.dll (x64, thin TSF shell, no Rust core)
rem   - XiaoXiongPinyin.dll (x86, thin TSF shell, no Rust core)
setlocal
cd /d %~dp0

set RUSTFLAGS=-C target-feature=+crt-static

echo ==^> 1. 构建 Rust 核心静态库 (x64: x86_64-pc-windows-msvc)...
del /q ..\..\core\target\x86_64-pc-windows-msvc\release\xiaoxiong_core.* 2>nul
cargo rustc --release --target x86_64-pc-windows-msvc --manifest-path ..\..\core\Cargo.toml --lib --crate-type staticlib
if errorlevel 1 goto :fail

echo ==^> 2. 编译 x64 TSF 外壳 DLL + XiaoXiongServer.exe...
cmake -S . -B build-x64 -A x64 -DXX_BUILD_SERVER=ON
if errorlevel 1 goto :fail
cmake --build build-x64 --config Release
if errorlevel 1 goto :fail

echo ==^> 3. 编译 x86 (32位) 极简 TSF 外壳 DLL...
cmake -S . -B build-x86 -A Win32 -DXX_BUILD_SERVER=OFF
if errorlevel 1 goto :fail
cmake --build build-x86 --config Release
if errorlevel 1 goto :fail

echo.
echo 构建完成:
echo   Server : build-x64\Release\XiaoXiongServer.exe
echo   x64 DLL: build-x64\Release\XiaoXiongPinyin.dll
echo   x86 DLL: build-x86\Release\XiaoXiongPinyin.dll
echo 完整词库 core\dicts\full.tsv（若存在）会由 install.bat 自动复制到安装目录。
exit /b 0

:fail
echo 构建失败，请检查上方报错。
exit /b 1
