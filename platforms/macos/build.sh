#!/usr/bin/env bash
set -euo pipefail

if [ -f "$HOME/.cargo/env" ]; then
  # shellcheck disable=SC1091
  source "$HOME/.cargo/env"
fi

ROOT_DIR="$(cd "$(dirname "$0")/../.." && pwd)"
CORE_DIR="$ROOT_DIR/core"
MACOS_DIR="$ROOT_DIR/platforms/macos"
BUILD_DIR="$MACOS_DIR/build"
APP_DIR="$BUILD_DIR/XiaoXiongPinyin.app"
SWIFT_CACHE="/tmp/xiaoxiong-swift-cache"
ICONSET_DIR="/tmp/XiaoXiongAppIcon.iconset"

echo "==> 1. 编译 Rust 核心静态库 (Release)..."
cargo build --manifest-path "$CORE_DIR/Cargo.toml" --release

echo "==> 2. 组装 macOS .app Bundle..."
rm -rf "$APP_DIR" "$ICONSET_DIR"
mkdir -p "$APP_DIR/Contents/MacOS" "$APP_DIR/Contents/Resources"
cp "$MACOS_DIR/Info.plist" "$APP_DIR/Contents/Info.plist"

if [ -f "$CORE_DIR/dicts/full.tsv" ]; then
  echo "==> 3. 打包完整词库到 Resources/full.tsv..."
  cp "$CORE_DIR/dicts/full.tsv" "$APP_DIR/Contents/Resources/full.tsv"
else
  echo "==> 3. 未检测到 core/dicts/full.tsv，将仅使用内置基础词库..."
fi

echo "==> 4. 生成小熊矢量图标 (XiaoXiong.pdf + XiaoXiongTemplate.tiff + AppIcon.icns)..."
mkdir -p "$SWIFT_CACHE"
swift -module-cache-path "$SWIFT_CACHE" \
  "$MACOS_DIR/scripts/make_icons.swift" \
  "$APP_DIR/Contents/Resources/XiaoXiong.pdf" \
  "$APP_DIR/Contents/Resources/XiaoXiongTemplate.tiff" \
  "$ICONSET_DIR" \
  "/tmp/xiaoxiong_icon_preview.png"
sips -s format icns "$ICONSET_DIR/icon_512x512.png" --out "$APP_DIR/Contents/Resources/AppIcon.icns" >/dev/null
rm -rf "$ICONSET_DIR"

echo "==> 5. 使用 swiftc 编译输入法外壳..."
swiftc \
  -O \
  -module-cache-path "$SWIFT_CACHE" \
  -pch-output-dir "$SWIFT_CACHE" \
  -import-objc-header "$MACOS_DIR/Bridging-Header.h" \
  "$MACOS_DIR/Sources/main.swift" \
  "$MACOS_DIR/Sources/CandidatePanel.swift" \
  "$MACOS_DIR/Sources/XiaoXiongInputController.swift" \
  "$CORE_DIR/target/release/libxiaoxiong_core.a" \
  -framework Cocoa \
  -framework InputMethodKit \
  -o "$APP_DIR/Contents/MacOS/XiaoXiongPinyin"

echo "==> 6. 本地临时签名 (ad-hoc)..."
codesign --force --deep --sign - "$APP_DIR"

echo ""
echo "==> 构建完成: $APP_DIR"
echo "安装到本机命令:"
echo "  rm -rf ~/Library/Input\\ Methods/XiaoXiongPinyin.app && cp -R \"$APP_DIR\" ~/Library/Input\\ Methods/"
echo "  /System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister -f ~/Library/Input\\ Methods/XiaoXiongPinyin.app"
echo "  pkill -f XiaoXiongPinyin || true; killall TextInputMenuAgent || true"
