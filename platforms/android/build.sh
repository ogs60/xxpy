#!/usr/bin/env bash
set -euo pipefail

if [ -f "$HOME/.cargo/env" ]; then
  # shellcheck disable=SC1091
  source "$HOME/.cargo/env"
fi

ROOT_DIR="$(cd "$(dirname "$0")/../.." && pwd)"
CORE_DIR="$ROOT_DIR/core"
ANDROID_DIR="$ROOT_DIR/platforms/android"

echo "==> 1. 使用 cargo-ndk 编译 Rust 核心 (.a)..."
(
  cd "$CORE_DIR"
  cargo ndk \
    -t arm64-v8a \
    -t armeabi-v7a \
    -t x86_64 \
    build --release
)
rm -rf "$ANDROID_DIR/app/src/main/jniLibs"
mkdir -p \
  "$ANDROID_DIR/app/src/main/cpp/libs/arm64-v8a" \
  "$ANDROID_DIR/app/src/main/cpp/libs/armeabi-v7a" \
  "$ANDROID_DIR/app/src/main/cpp/libs/x86_64"
cp "$CORE_DIR/target/aarch64-linux-android/release/libxiaoxiong_core.a" "$ANDROID_DIR/app/src/main/cpp/libs/arm64-v8a/"
cp "$CORE_DIR/target/armv7-linux-androideabi/release/libxiaoxiong_core.a" "$ANDROID_DIR/app/src/main/cpp/libs/armeabi-v7a/"
cp "$CORE_DIR/target/x86_64-linux-android/release/libxiaoxiong_core.a" "$ANDROID_DIR/app/src/main/cpp/libs/x86_64/"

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
