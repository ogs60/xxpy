@echo off
rem 小熊拼音 Windows 外壳构建（需要 Rust + Visual Studio C++ 工具链 + CMake）
setlocal
cd /d %~dp0

echo ==^> 1. 构建 Rust 核心静态库 (Release)...
cargo build --release --manifest-path ..\..\core\Cargo.toml
if errorlevel 1 goto :fail

echo ==^> 2. CMake 配置 (x64)...
cmake -S . -B build -A x64
if errorlevel 1 goto :fail

echo ==^> 3. 编译 TSF 外壳 DLL...
cmake --build build --config Release
if errorlevel 1 goto :fail

echo.
echo 构建完成: build\Release\XiaoXiongPinyin.dll
echo 完整词库 core\dicts\full.tsv（若存在）请与 DLL 放在同一目录，安装脚本会自动处理。
exit /b 0

:fail
echo 构建失败，请检查上方报错。
exit /b 1
