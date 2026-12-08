@echo off
chcp 65001 >nul
rem Install XiaoXiong Pinyin TSF IME (Run as Administrator)
setlocal
cd /d %~dp0

net session >nul 2>&1
if errorlevel 1 (
    echo 请右键以管理员身份运行本脚本。
    pause
    exit /b 1
)

set DEST=%ProgramFiles%\XiaoXiongPinyin
set DLL=build\Release\XiaoXiongPinyin.dll
if not exist "%DLL%" set DLL=XiaoXiongPinyin.dll
if not exist "%DLL%" (
    echo 找不到 XiaoXiongPinyin.dll，请先运行 build.bat 构建，或把预编译 DLL 放到本目录。
    pause
    exit /b 1
)

echo ==^> 安装到 %DEST% ...
if not exist "%DEST%" mkdir "%DEST%"
copy /y "%DLL%" "%DEST%\XiaoXiongPinyin.dll" >nul
if exist "..\..\core\dicts\full.tsv" copy /y "..\..\core\dicts\full.tsv" "%DEST%\full.tsv" >nul
if exist "full.tsv" copy /y "full.tsv" "%DEST%\full.tsv" >nul

echo ==^> 注册 TSF 输入法...
regsvr32 /s "%DEST%\XiaoXiongPinyin.dll"
if errorlevel 1 (
    echo 注册失败（请确认没有缺失依赖或权限不足）。
    pause
    exit /b 1
)

echo.
echo 安装完成。请去 设置 - 时间和语言 - 语言和区域 - 中文 - 键盘，
echo 添加「小熊拼音」即可使用（Shift 单击切换中英）。
pause
