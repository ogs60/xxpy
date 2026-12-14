#!/usr/bin/env bash
# 打包 GitHub Release：构建 macOS 输入法并生成可分发 zip。
# 用法: ./scripts/package_release.sh [版本号]   例: ./scripts/package_release.sh v0.1.6
set -euo pipefail
cd "$(dirname "$0")/.."

VERSION="${1:-v0.1.5}"

echo "==> 构建 macOS 输入法 ($VERSION)..."
(cd platforms/macos && ./build.sh)

APP_SRC="platforms/macos/build/XiaoXiongPinyin.app"
if [ ! -d "$APP_SRC" ] || [ ! -x "$APP_SRC/Contents/MacOS/XiaoXiongPinyin" ]; then
    echo "错误：构建产物不完整: $APP_SRC" >&2
    exit 1
fi

if [ ! -f "$APP_SRC/Contents/Resources/full.tsv" ]; then
    echo "警告：未在 $APP_SRC/Contents/Resources/ 中检测到 full.tsv，本次发布包将仅含内置基础词库。"
fi

STAGE_ROOT="build/release"
STAGE="$STAGE_ROOT/XiaoXiongPinyin-$VERSION"
rm -rf "$STAGE_ROOT"
mkdir -p "$STAGE"
cp -R "$APP_SRC" "$STAGE/"
cp scripts/install.command "$STAGE/"
chmod +x "$STAGE/install.command"
if [ -f README.md ]; then
    cp README.md "$STAGE/"
fi

ZIP="build/XiaoXiongPinyin-$VERSION-macos.zip"
rm -f "$ZIP"
(cd "$STAGE_ROOT" && zip -qr "../../$ZIP" "XiaoXiongPinyin-$VERSION")

echo ""
echo "打包完成: $ZIP"
shasum -a 256 "$ZIP"
echo "发布命令: gh release create $VERSION \"$ZIP\" --title \"小熊拼音 $VERSION\" --notes \"macOS 预编译包：解压后双击 install.command 安装\""
