#!/usr/bin/env bash
set -euo pipefail

if [ -f "$HOME/.cargo/env" ]; then
  # shellcheck disable=SC1091
  source "$HOME/.cargo/env"
fi

if ! command -v cargo >/dev/null 2>&1; then
  echo "错误：未找到 cargo，请先安装 Rust 工具链。" >&2
  exit 1
fi
if ! command -v swiftc >/dev/null 2>&1; then
  echo "错误：未找到 swiftc，请先安装 Xcode Command Line Tools (xcode-select --install)。" >&2
  exit 1
fi

ROOT_DIR="$(cd "$(dirname "$0")/../.." && pwd)"
CORE_DIR="$ROOT_DIR/core"
MACOS_DIR="$ROOT_DIR/platforms/macos"
BUILD_DIR="$MACOS_DIR/build"
APP_DIR="$BUILD_DIR/XiaoXiongPinyin.app"
CORE_LIB="$CORE_DIR/target/release/libxiaoxiong_core.a"
SWIFT_CACHE="/tmp/xiaoxiong-swift-cache"
ICONSET_DIR="/tmp/XiaoXiongAppIcon.iconset"

echo "==> 1. 编译 Rust 核心静态库 (Release)..."
cargo build --manifest-path "$CORE_DIR/Cargo.toml" --release --lib
if [ ! -s "$CORE_LIB" ]; then
  echo "错误：未生成有效的静态库 $CORE_LIB" >&2
  exit 1
fi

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
  "$CORE_LIB" \
  -framework Cocoa \
  -framework InputMethodKit \
  -o "$APP_DIR/Contents/MacOS/XiaoXiongPinyin"

echo "==> 6. 本地临时签名 (ad-hoc) 并校验..."
codesign --force --deep --sign - "$APP_DIR"
codesign --verify --deep --strict "$APP_DIR"

echo ""
echo "==> 构建完成: $APP_DIR"
if [ "${1:-}" = "--install" ]; then
  echo "==> 正在安装到本机 ~/Library/Input Methods/ ..."
  DEST="$HOME/Library/Input Methods"
  mkdir -p "$DEST"
  pkill -x XiaoXiongPinyin 2>/dev/null || true
  sleep 0.3
  rm -rf "$DEST/XiaoXiongPinyin.app"
  cp -R "$APP_DIR" "$DEST/"
  /System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister -f "$DEST/XiaoXiongPinyin.app" || true
  pkill -x XiaoXiongPinyin 2>/dev/null || true
  killall TextInputMenuAgent 2>/dev/null || true
  echo "==> 本机安装并刷新完成。"
else
  echo "安装到本机命令（或直接运行 ./build.sh --install）:"
  echo "  pkill -x XiaoXiongPinyin || true"
  echo "  rm -rf ~/Library/Input\\ Methods/XiaoXiongPinyin.app && cp -R \"$APP_DIR\" ~/Library/Input\\ Methods/"
  echo "  /System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister -f ~/Library/Input\\ Methods/XiaoXiongPinyin.app"
  echo "  pkill -x XiaoXiongPinyin || true; killall TextInputMenuAgent || true"
fi
