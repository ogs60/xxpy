@echo off
chcp 65001 >nul
rem Uninstall XiaoXiong Pinyin TSF IME (x64 + x86, Run as Administrator)
setlocal

net session >nul 2>&1
if errorlevel 1 (
    echo 请右键以管理员身份运行本脚本。
    pause
    exit /b 1
)

set DEST=%ProgramFiles%\XiaoXiongPinyin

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
