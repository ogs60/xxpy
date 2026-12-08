#!/usr/bin/env bash
set -euo pipefail

if [ -f "$HOME/.cargo/env" ]; then
  # shellcheck disable=SC1091
  source "$HOME/.cargo/env"
fi

ROOT_DIR="$(cd "$(dirname "$0")/../.." && pwd)"
CORE_DIR="$ROOT_DIR/core"
ANDROID_DIR="$ROOT_DIR/platforms/android"

echo "==> 1. 使用 cargo-ndk 编译 Rust 核心 (.so)..."
cargo ndk \
  -t arm64-v8a \
  -t armeabi-v7a \
  -t x86_64 \
  -o "$ANDROID_DIR/app/src/main/jniLibs" \
  build --manifest-path "$CORE_DIR/Cargo.toml" --release

if [ -f "$CORE_DIR/dicts/full.tsv" ]; then
  echo "==> 2. 复制完整词库到 assets/full.tsv..."
  mkdir -p "$ANDROID_DIR/app/src/main/assets"
  cp "$CORE_DIR/dicts/full.tsv" "$ANDROID_DIR/app/src/main/assets/full.tsv"
else
  echo "==> 2. 未检测到 core/dicts/full.tsv，APK 将仅带内置基础词库..."
fi

echo "==> 3. 编译 Android APK..."
cd "$ANDROID_DIR"
if [ -x "./gradlew" ]; then
  ./gradlew assembleDebug
else
  gradle assembleDebug
fi

echo ""
echo "==> 构建完成: $ANDROID_DIR/app/build/outputs/apk/debug/app-debug.apk"
