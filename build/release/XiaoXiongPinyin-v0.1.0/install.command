#!/bin/bash
# 给最终用户的安装脚本：双击运行即可（.command 文件）。
# 把同目录下的 XiaoXiongPinyin.app 安装到 ~/Library/Input Methods/
set -e
cd "$(dirname "$0")"

APP="XiaoXiongPinyin.app"
DEST="$HOME/Library/Input Methods"

if [ ! -d "$APP" ]; then
    echo "错误：当前目录下找不到 $APP，请确认解压完整。"
    read -p "按回车退出..."
    exit 1
fi

echo "==> 移除下载隔离标记..."
xattr -dr com.apple.quarantine "$APP" 2>/dev/null || true

echo "==> 安装到 $DEST ..."
mkdir -p "$DEST"
rm -rf "$DEST/$APP"
cp -R "$APP" "$DEST/"

echo "==> 注册输入法..."
/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister -f "$DEST/$APP" || true

echo "==> 重启输入法菜单..."
pkill -f XiaoXiongPinyin 2>/dev/null || true
killall TextInputMenuAgent 2>/dev/null || true

echo
echo "安装完成！"
echo "接下来：系统设置 → 键盘 → 输入法 → 编辑 → + → 简体中文，添加「小熊拼音」。"
echo "如果列表里没有，请注销并重新登录后再添加。"
read -p "按回车退出..."
