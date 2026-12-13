@echo off
chcp 65001 >nul
rem Install XiaoXiong Pinyin TSF IME (x64 + x86 thin DLLs + XiaoXiongServer.exe, Run as Administrator)
setlocal
cd /d %~dp0

net session >nul 2>&1
if errorlevel 1 (
    echo 请右键以管理员身份运行本脚本。
    pause
    exit /b 1
)

set DEST=%ProgramFiles%\XiaoXiongPinyin

set SRV=build-x64\Release\XiaoXiongServer.exe
if not exist "%SRV%" set SRV=XiaoXiongServer.exe

set DLL64=build-x64\Release\XiaoXiongPinyin.dll
if not exist "%DLL64%" set DLL64=XiaoXiongPinyin.dll

set DLL32=build-x86\Release\XiaoXiongPinyin.dll
if not exist "%DLL32%" set DLL32=XiaoXiongPinyin32.dll

if not exist "%SRV%" (
    echo 找不到 XiaoXiongServer.exe，请先运行 build.bat 构建，或把预编译文件放到本目录。
    pause
    exit /b 1
)
if not exist "%DLL64%" if not exist "%DLL32%" (
    echo 找不到 XiaoXiongPinyin.dll，请先运行 build.bat 构建。
    pause
    exit /b 1
)

echo ==^> 停止旧版 XiaoXiongServer.exe...
taskkill /im XiaoXiongServer.exe >nul 2>&1
timeout /t 1 /nobreak >nul
taskkill /f /im XiaoXiongServer.exe >nul 2>&1

echo ==^> 安装到 %DEST% ...
if not exist "%DEST%" mkdir "%DEST%"

del /f /q "%DEST%\XiaoXiongPinyin*.dll.old*" >nul 2>&1
set NEED_RESTART=0

copy /y "%SRV%" "%DEST%\XiaoXiongServer.exe" >nul
if errorlevel 1 (
    echo [错误] 复制 XiaoXiongServer.exe 失败！
    pause
    exit /b 1
)

if exist "%DLL64%" (
    if exist "%DEST%\XiaoXiongPinyin.dll" del /f /q "%DEST%\XiaoXiongPinyin.dll" >nul 2>&1
    if exist "%DEST%\XiaoXiongPinyin.dll" (
        set NEED_RESTART=1
        move /y "%DEST%\XiaoXiongPinyin.dll" "%DEST%\XiaoXiongPinyin.dll.old%RANDOM%" >nul 2>&1
    )
    if exist "%DEST%\XiaoXiongPinyin.dll" (
        echo [错误] 无法替换 %DEST%\XiaoXiongPinyin.dll，文件正被占用。
        pause
        exit /b 1
    )
    copy /y "%DLL64%" "%DEST%\XiaoXiongPinyin.dll" >nul
    if errorlevel 1 (
        echo [错误] 复制 x64 DLL 失败！
        pause
        exit /b 1
    )
)

if exist "%DLL32%" (
    if exist "%DEST%\XiaoXiongPinyin32.dll" del /f /q "%DEST%\XiaoXiongPinyin32.dll" >nul 2>&1
    if exist "%DEST%\XiaoXiongPinyin32.dll" (
        set NEED_RESTART=1
        move /y "%DEST%\XiaoXiongPinyin32.dll" "%DEST%\XiaoXiongPinyin32.dll.old%RANDOM%" >nul 2>&1
    )
    if exist "%DEST%\XiaoXiongPinyin32.dll" (
        echo [错误] 无法替换 %DEST%\XiaoXiongPinyin32.dll，文件正被占用。
        pause
        exit /b 1
    )
    copy /y "%DLL32%" "%DEST%\XiaoXiongPinyin32.dll" >nul
    if errorlevel 1 (
        echo [错误] 复制 x86 DLL 失败！
        pause
        exit /b 1
    )
)

if exist "..\..\core\dicts\full.tsv" copy /y "..\..\core\dicts\full.tsv" "%DEST%\full.tsv" >nul
if exist "full.tsv" copy /y "full.tsv" "%DEST%\full.tsv" >nul

echo ==^> 注册 TSF 输入法...
if exist "%DEST%\XiaoXiongPinyin.dll" (
    "%SystemRoot%\System32\regsvr32.exe" /s "%DEST%\XiaoXiongPinyin.dll"
    if errorlevel 1 (
        echo [错误] 注册 x64 DLL 失败。
        pause
        exit /b 1
    )
    for %%F in ("%DEST%\XiaoXiongPinyin.dll") do echo 已安装 x64 DLL: %%~tF  大小: %%~zF 字节
)

if exist "%DEST%\XiaoXiongPinyin32.dll" (
    if exist "%SystemRoot%\SysWOW64\regsvr32.exe" (
        "%SystemRoot%\SysWOW64\regsvr32.exe" /s "%DEST%\XiaoXiongPinyin32.dll"
    ) else (
        "%SystemRoot%\System32\regsvr32.exe" /s "%DEST%\XiaoXiongPinyin32.dll"
    )
    if errorlevel 1 (
        echo [错误] 注册 x86 DLL 失败。
        pause
        exit /b 1
    )
    for %%F in ("%DEST%\XiaoXiongPinyin32.dll") do echo 已安装 x86 DLL: %%~tF  大小: %%~zF 字节
)

for %%F in ("%DEST%\XiaoXiongServer.exe") do echo 已安装 Server : %%~tF  大小: %%~zF 字节

echo ==^> 配置开机自启并以普通用户权限启动 XiaoXiongServer.exe...
reg add "HKLM\Software\Microsoft\Windows\CurrentVersion\Run" /v "XiaoXiongPinyinServer" /t REG_SZ /d "\"%DEST%\XiaoXiongServer.exe\"" /f >nul
explorer.exe "%DEST%\XiaoXiongServer.exe"

echo.
if "%NEED_RESTART%"=="1" (
    echo [重要提示] 检测到旧版 DLL 正被已打开的程序占用，已自动移开并写入新版。
    echo 词库与引擎升级已随 XiaoXiongServer.exe 立即生效；如需刷新外壳逻辑，请重启对应应用。
    echo.
)
echo 安装完成。请去 设置 - 时间和语言 - 语言和区域 - 中文 - 键盘，
echo 添加「小熊拼音」即可使用（Shift 单击或点击任务栏「中/英」切换中英）。
pause
