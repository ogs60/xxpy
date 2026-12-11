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

rem 清理历史残留备份，若当前 DLL 被已打开的软件占用，先同盘改名移开再写入新版
del /f /q "%DEST%\XiaoXiongPinyin.dll.old*" >nul 2>&1
set NEED_RESTART=0
if exist "%DEST%\XiaoXiongPinyin.dll" del /f /q "%DEST%\XiaoXiongPinyin.dll" >nul 2>&1
if exist "%DEST%\XiaoXiongPinyin.dll" (
    set NEED_RESTART=1
    move /y "%DEST%\XiaoXiongPinyin.dll" "%DEST%\XiaoXiongPinyin.dll.old%RANDOM%" >nul 2>&1
)
if exist "%DEST%\XiaoXiongPinyin.dll" (
    echo [错误] 无法替换 %DEST%\XiaoXiongPinyin.dll，文件正被系统或软件占用。
    echo 请先切回其他输入法、关闭微信/记事本等应用（或运行 uninstall.bat 后注销重登），再重新运行本脚本。
    pause
    exit /b 1
)

copy /y "%DLL%" "%DEST%\XiaoXiongPinyin.dll" >nul
if errorlevel 1 (
    echo [错误] 复制 XiaoXiongPinyin.dll 失败！
    pause
    exit /b 1
)
if exist "..\..\core\dicts\full.tsv" copy /y "..\..\core\dicts\full.tsv" "%DEST%\full.tsv" >nul
if exist "full.tsv" copy /y "full.tsv" "%DEST%\full.tsv" >nul

echo ==^> 注册 TSF 输入法...
regsvr32 /s "%DEST%\XiaoXiongPinyin.dll"
if errorlevel 1 (
    echo 注册失败（请确认没有缺失依赖或权限不足）。
    pause
    exit /b 1
)

for %%F in ("%DEST%\XiaoXiongPinyin.dll") do echo 已安装 DLL: %%~tF  大小: %%~zF 字节
echo.
if "%NEED_RESTART%"=="1" (
    echo [重要提示] 检测到旧版 DLL 正被已打开的程序占用，已自动移开并写入新版。
    echo 请彻底退出并重新打开微信/测试软件（或注销重登 Windows），否则当前窗口仍会使用内存中的旧版！
    echo.
)
echo 安装完成。请去 设置 - 时间和语言 - 语言和区域 - 中文 - 键盘，
echo 添加「小熊拼音」即可使用（Shift 单击切换中英）。
echo 若任务栏/切换列表里的小熊图标仍为空白（系统缓存），注销重登 Windows 后即可刷新显示。
pause
