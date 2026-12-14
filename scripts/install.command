#!/bin/bash
# 给最终用户的安装脚本：双击运行即可（.command 文件）。
# 把同目录下的 XiaoXiongPinyin.app 安装到 ~/Library/Input Methods/
set -euo pipefail
cd "$(dirname "$0")"

APP="XiaoXiongPinyin.app"
DEST="$HOME/Library/Input Methods"

pause_exit() {
    local code="${1:-0}"
    echo
    read -r -p "按回车退出..."
    exit "$code"
}

if [ ! -d "$APP" ] || [ ! -x "$APP/Contents/MacOS/XiaoXiongPinyin" ]; then
    echo "错误：当前目录下找不到完整的 $APP，请确认压缩包已完整解压。"
    pause_exit 1
fi

echo "==> 1. 停止正在运行的旧版小熊拼音..."
# 使用 -x 精确匹配进程名，避免路径中含 XiaoXiongPinyin 时误杀安装脚本自身
pkill -x XiaoXiongPinyin 2>/dev/null || true
sleep 0.4

echo "==> 2. 移除下载隔离标记..."
xattr -dr com.apple.quarantine "$APP" 2>/dev/null || true

echo "==> 3. 安装到 $DEST ..."
mkdir -p "$DEST"
rm -rf "$DEST/$APP"
cp -R "$APP" "$DEST/"
xattr -dr com.apple.quarantine "$DEST/$APP" 2>/dev/null || true

if [ -f "$DEST/$APP/Contents/Resources/full.tsv" ]; then
    echo "已检测到完整词库 Resources/full.tsv。"
else
    echo "提示：当前包未包含 full.tsv，将使用内置基础词库。"
fi

echo "==> 4. 注册输入法..."
/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister -f "$DEST/$APP" || true

echo "==> 5. 刷新输入法菜单..."
pkill -x XiaoXiongPinyin 2>/dev/null || true
killall TextInputMenuAgent 2>/dev/null || true

echo
echo "安装完成！"
echo "接下来：系统设置 → 键盘 → 输入法 → 编辑 → + → 简体中文，添加「小熊拼音」。"
echo "若已是升级覆盖安装，切换一下输入法即可生效；若列表未刷新，注销重登 macOS 即可。"
pause_exit 0
