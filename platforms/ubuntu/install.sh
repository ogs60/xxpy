#!/usr/bin/env bash
# 小熊拼音 Ubuntu (Fcitx5) 安装脚本。
#
# 用法：
#   ./install.sh            系统级安装（sudo，装到 /usr/lib/.../fcitx5 与 /usr/share/fcitx5），推荐
#   ./install.sh --user     用户级安装（免 sudo，装到 ~/.local；插件 .so 用绝对路径注册）
#
# 前提：Ubuntu 22.04+ / Fcitx5 5.1（Ubuntu 24.04 自带）。若系统未把 Fcitx5 设为
# 默认输入法框架，先执行：sudo apt install fcitx5 fcitx5-configtool && im-config -n fcitx5
# 然后注销重新登录。
set -euo pipefail

MODE="${1:-system}"
case "$MODE" in
  system|--system) MODE=system ;;
  --user) MODE=user ;;
  *) echo "用法: $0 [--system|--user]" >&2; exit 2 ;;
esac

UBUNTU_DIR="$(cd "$(dirname "$0")" && pwd)"
BUILD_DIR="$UBUNTU_DIR/build"
STAGE_DIR="$BUILD_DIR/stage"

# 未构建或暂存目录缺失时先构建。
if [ ! -f "$STAGE_DIR/lib/fcitx5/libxiaoxiong.so" ]; then
  bash "$UBUNTU_DIR/build.sh"
fi

restart_fcitx5() {
  if pgrep -x fcitx5 >/dev/null 2>&1; then
    echo "==> 正在重启 fcitx5..."
    killall fcitx5 2>/dev/null || true
    sleep 1
    if [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]; then
      setsid fcitx5 -d >/dev/null 2>&1 < /dev/null || true
    fi
  fi
}

print_next_steps() {
  cat <<'EOF'

==> 安装完成。接下来：
  1. 确认默认框架为 Fcitx5（未切换过时执行后注销重登）：
       sudo apt install fcitx5 fcitx5-configtool
       im-config -n fcitx5
  2. 打开「Fcitx5 配置」→ 输入法 → 添加「小熊拼音」并移到首位；
     或在 GNOME 设置 → 键盘 → 输入源中添加（若框架已切到 Fcitx5）。
  3. 用 Ctrl+Space（Fcitx5 默认切换键）在「小熊拼音」与英文键盘间切换；
     组词状态下按 Shift 单击切换中英（与 macOS/Windows 端一致）。
如候选窗未出现或输入法不存在，请注销重新登录后再试。
EOF
}

if [ "$MODE" = system ]; then
  echo "==> 系统安装 (sudo)..."
  # 用 cmake --install 按标准布局安装（/usr/lib/x86_64-linux-gnu/fcitx5 等）。
  sudo cmake --install "$BUILD_DIR"
  # 词库装到 /usr/share/xiaoxiong（cmake 安装列表已包含，存在才装）。
  restart_fcitx5
else
  USER_LIB_DIR="$HOME/.local/lib/fcitx5"
  USER_ADDON_CONF="$HOME/.local/share/fcitx5/addon/xiaoxiong.conf"
  echo "==> 用户级安装到 ~/.local ..."
  mkdir -p "$USER_LIB_DIR" \
           "$(dirname "$USER_ADDON_CONF")" \
           "$HOME/.local/share/fcitx5/inputmethod" \
           "$HOME/.local/share/icons/hicolor/scalable/apps" \
           "$HOME/.local/share/xiaoxiong"
  cp "$STAGE_DIR/lib/fcitx5/libxiaoxiong.so" "$USER_LIB_DIR/"
  # Fcitx5 默认只在系统 addon 目录（含 FCITX_ADDON_DIRS）搜 .so，
  # 用户级安装把 Library 写成绝对路径（去掉 .so 后缀，加载器会补全）。
  sed "s|^Library=.*|Library=$USER_LIB_DIR/libxiaoxiong|" \
      "$STAGE_DIR/share/fcitx5/addon/xiaoxiong.conf" > "$USER_ADDON_CONF"
  cp "$STAGE_DIR/share/fcitx5/inputmethod/xiaoxiong.conf" \
     "$HOME/.local/share/fcitx5/inputmethod/xiaoxiong.conf"
  cp "$STAGE_DIR/share/icons/hicolor/scalable/apps/fcitx-xiaoxiong.svg" \
     "$HOME/.local/share/icons/hicolor/scalable/apps/"
  if [ -f "$STAGE_DIR/share/xiaoxiong/full.tsv" ]; then
    cp "$STAGE_DIR/share/xiaoxiong/full.tsv" "$HOME/.local/share/xiaoxiong/full.tsv"
  fi
  gtk-update-icon-cache -q "$HOME/.local/share/icons/hicolor" 2>/dev/null || true
  restart_fcitx5
fi

print_next_steps
