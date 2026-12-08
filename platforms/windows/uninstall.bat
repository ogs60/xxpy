@echo off
rem 卸载小熊拼音（需要管理员权限：右键以管理员身份运行）
setlocal

net session >nul 2>&1
if errorlevel 1 (
    echo 请右键以管理员身份运行本脚本。
    pause
    exit /b 1
)

set DEST=%ProgramFiles%\XiaoXiongPinyin

echo ==^> 注销 TSF 输入法...
if exist "%DEST%\XiaoXiongPinyin.dll" regsvr32 /u /s "%DEST%\XiaoXiongPinyin.dll"

echo ==^> 删除安装目录（若 DLL 被占用请重启后再删）...
rmdir /s /q "%DEST%" 2>nul

echo.
echo 卸载完成。用户词库在 %%APPDATA%%\XiaoXiongPinyin\user.tsv，未删除。
pause
