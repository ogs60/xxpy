#!/usr/bin/env bash
set -euo pipefail

if [ -f "$HOME/.cargo/env" ]; then
  # shellcheck disable=SC1091
  source "$HOME/.cargo/env"
fi

ROOT_DIR="$(cd "$(dirname "$0")/../.." && pwd)"
CORE_DIR="$ROOT_DIR/core"
UBUNTU_DIR="$ROOT_DIR/platforms/ubuntu"
BUILD_DIR="$UBUNTU_DIR/build"
STAGE_DIR="$BUILD_DIR/stage"

missing=""
command -v cargo >/dev/null 2>&1 || missing="$missing cargo(rustc)"
command -v cmake >/dev/null 2>&1 || missing="$missing cmake"
if [ -n "$missing" ]; then
  echo "错误：未找到:$missing" >&2
  echo "Ubuntu 下一键安装依赖：sudo apt install build-essential cmake cargo rustc libfcitx5core-dev fcitx5 fcitx5-configtool libxcb1-dev libxcb-randr0-dev libcairo2-dev libpango1.0-dev libwayland-dev" >&2
  exit 1
fi

# 自绘候选窗依赖头文件检查（xcb/cairo/pango/wayland-client）。
for pkg in xcb xcb-randr cairo pangocairo wayland-client; do
  if ! pkg-config --exists "$pkg" 2>/dev/null; then
    echo "警告：未找到 pkg-config 包 $pkg，cmake 将报错。请先安装：sudo apt install libxcb1-dev libxcb-randr0-dev libcairo2-dev libpango1.0-dev libwayland-dev" >&2
    break
  fi
done

# Fcitx5 开发头文件检查（libfcitx5core-dev）。cmake 的 find_package 会给出更精确的错误。
if [ ! -f /usr/include/Fcitx5/Core/fcitx/inputmethodengine.h ] \
   && [ ! -f /usr/include/fcitx/inputmethodengine.h ]; then
  echo "警告：未在标准 include 路径找到 Fcitx5Core 头文件，仍继续尝试 cmake（可能安装在非标准前缀）。" >&2
  echo "如构建失败，请先安装：sudo apt install libfcitx5core-dev fcitx5" >&2
fi

echo "==> 1. 编译 Rust 核心静态库 (Release)..."
cargo build --manifest-path "$CORE_DIR/Cargo.toml" --release --lib
CORE_LIB="$CORE_DIR/target/release/libxiaoxiong_core.a"
if [ ! -s "$CORE_LIB" ]; then
  echo "错误：未生成有效的静态库 $CORE_LIB" >&2
  exit 1
fi

echo "==> 2. 编译 Fcitx5 插件 (libxiaoxiong.so)..."
# 前缀固定 /usr：Fcitx5 只在系统 addon 目录（/usr/lib/<arch>/fcitx5）搜插件 .so，
# 用默认前缀 /usr/local 会让 FCITX_INSTALL_* 指向搜不到的目录。
cmake -S "$UBUNTU_DIR" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX=/usr
cmake --build "$BUILD_DIR" --parallel

echo "==> 3. 运行外壳纯逻辑测试 (KeyMap + JsonState)..."
"$BUILD_DIR/xiaoxiong_logic_test"

echo "==> 4. 组装暂存目录 (stage/)..."
rm -rf "$STAGE_DIR"
mkdir -p "$STAGE_DIR/lib/fcitx5" \
         "$STAGE_DIR/share/fcitx5/addon" \
         "$STAGE_DIR/share/fcitx5/inputmethod" \
         "$STAGE_DIR/share/icons/hicolor/scalable/apps" \
         "$STAGE_DIR/share/xiaoxiong"
cp "$BUILD_DIR/libxiaoxiong.so" "$STAGE_DIR/lib/fcitx5/"
cp "$UBUNTU_DIR/conf/xiaoxiong.addon.conf" "$STAGE_DIR/share/fcitx5/addon/xiaoxiong.conf"
cp "$UBUNTU_DIR/conf/xiaoxiong.inputmethod.conf" "$STAGE_DIR/share/fcitx5/inputmethod/xiaoxiong.conf"
cp "$UBUNTU_DIR/conf/fcitx-xiaoxiong.svg" "$STAGE_DIR/share/icons/hicolor/scalable/apps/"
mkdir -p "$STAGE_DIR/share/fcitx5/themes/xiaoxiong-sogou"
cp "$UBUNTU_DIR/themes/xiaoxiong-sogou/theme.conf" "$STAGE_DIR/share/fcitx5/themes/xiaoxiong-sogou/"
if [ -f "$CORE_DIR/dicts/full.tsv" ]; then
  cp "$CORE_DIR/dicts/full.tsv" "$STAGE_DIR/share/xiaoxiong/"
else
  echo "    未检测到 core/dicts/full.tsv，将仅使用内置基础词库（如需完整词库先运行 scripts/import_rime_dict.py）。"
fi

echo ""
echo "==> 构建完成: $BUILD_DIR/libxiaoxiong.so（暂存于 $STAGE_DIR）"
echo "安装（系统级，推荐）:  $UBUNTU_DIR/install.sh"
echo "安装（用户级，免 sudo）: $UBUNTU_DIR/install.sh --user"
