@echo off
chcp 65001 >nul
rem Uninstall XiaoXiong Pinyin TSF IME (Run as Administrator)
setlocal

net session >nul 2>&1
if errorlevel 1 (
    echo 请右键以管理员身份运行本脚本。
    pause
    exit /b 1
)

set DEST=%ProgramFiles%\XiaoXiongPinyin

echo ==^> 优雅退出 XiaoXiongServer.exe...
taskkill /im XiaoXiongServer.exe >nul 2>&1
timeout /t 1 /nobreak >nul
taskkill /f /im XiaoXiongServer.exe >nul 2>&1

echo ==^> 移除开机自启项...
reg delete "HKLM\Software\Microsoft\Windows\CurrentVersion\Run" /v "XiaoXiongPinyinServer" /f >nul 2>&1

echo ==^> 注销 TSF 输入法...
if exist "%DEST%\XiaoXiongPinyin.dll" (
    "%SystemRoot%\System32\regsvr32.exe" /u /s "%DEST%\XiaoXiongPinyin.dll"
)
if exist "%DEST%\XiaoXiongPinyin32.dll" (
    if exist "%SystemRoot%\SysWOW64\regsvr32.exe" (
        "%SystemRoot%\SysWOW64\regsvr32.exe" /u /s "%DEST%\XiaoXiongPinyin32.dll"
    ) else (
        "%SystemRoot%\System32\regsvr32.exe" /u /s "%DEST%\XiaoXiongPinyin32.dll"
    )
)

echo ==^> 删除安装目录（若 DLL 被占用请重启后再删）...
rmdir /s /q "%DEST%" 2>nul

echo.
echo 卸载完成。用户词库位于 %%APPDATA%%\XiaoXiongPinyin\user.tsv（未删除）。
pause
