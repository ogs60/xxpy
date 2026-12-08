#!/bin/bash
# 打包 GitHub Release：构建 macOS 输入法并生成可分发 zip。
# 用法: ./scripts/package_release.sh [版本号]   例: ./scripts/package_release.sh v0.1.0
set -e
cd "$(dirname "$0")/.."
ROOT="$(pwd)"
VERSION="${1:-v0.1.0}"

echo "==> 构建 macOS 输入法..."
(cd platforms/macos && ./build.sh)

APP_SRC="platforms/macos/build/XiaoXiongPinyin.app"
if [ ! -d "$APP_SRC" ]; then
    echo "错误：构建产物不存在: $APP_SRC"
    exit 1
fi

STAGE="build/release/XiaoXiongPinyin-$VERSION"
rm -rf build/release
mkdir -p "$STAGE"
cp -R "$APP_SRC" "$STAGE/"
cp scripts/install.command "$STAGE/"
chmod +x "$STAGE/install.command"
cp README.md "$STAGE/" 2>/dev/null || true

ZIP="build/XiaoXiongPinyin-$VERSION-macos.zip"
(cd build/release && zip -qr "../../$ZIP" "XiaoXiongPinyin-$VERSION")

echo
echo "打包完成: $ZIP"
echo "发布: gh release create $VERSION \"$ZIP\" --title \"小熊拼音 $VERSION\" --notes \"macOS 预编译包：解压后双击 install.command 安装\""
