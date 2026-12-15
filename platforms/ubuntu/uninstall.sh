#!/usr/bin/env bash
# 小熊拼音 Ubuntu (Fcitx5) 卸载脚本，与 install.sh 的两种模式对应。
#
# 用法：
#   ./uninstall.sh            卸载系统级安装（sudo）
#   ./uninstall.sh --user     卸载用户级安装
#   加 --purge 可同时删除用户词频文件 ~/.local/share/xiaoxiong/user_dict.tsv
set -euo pipefail

MODE=system
PURGE=0
for a in "$@"; do
  case "$a" in
    --system) MODE=system ;;
    --user) MODE=user ;;
    --purge) PURGE=1 ;;
    *) echo "用法: $0 [--system|--user] [--purge]" >&2; exit 2 ;;
  esac
done

UBUNTU_DIR="$(cd "$(dirname "$0")" && pwd)"

# 与 CMakeLists 的安装布局保持一致（系统级用 /usr 前缀下的标准目录）。
SYSTEM_FILES="
/usr/lib/x86_64-linux-gnu/fcitx5/libxiaoxiong.so
/usr/lib/fcitx5/libxiaoxiong.so
/usr/share/fcitx5/addon/xiaoxiong.conf
/usr/share/fcitx5/inputmethod/xiaoxiong.conf
/usr/share/icons/hicolor/scalable/apps/fcitx-xiaoxiong.svg
/usr/share/xiaoxiong/full.tsv
"

if [ "$MODE" = system ]; then
  echo "==> 卸载系统级安装 (sudo)..."
  for f in $SYSTEM_FILES; do
    if [ -e "$f" ]; then
      sudo rm -f "$f"
      echo "    已删除 $f"
    fi
  done
else
  echo "==> 卸载用户级安装..."
  rm -f "$HOME/.local/lib/fcitx5/libxiaoxiong.so" \
        "$HOME/.local/share/fcitx5/addon/xiaoxiong.conf" \
        "$HOME/.local/share/fcitx5/inputmethod/xiaoxiong.conf" \
        "$HOME/.local/share/icons/hicolor/scalable/apps/fcitx-xiaoxiong.svg" \
        "$HOME/.local/share/xiaoxiong/full.tsv"
fi

if [ "$PURGE" = 1 ]; then
  rm -f "$HOME/.local/share/xiaoxiong/user_dict.tsv"
  echo "    已删除用户词频 ~/.local/share/xiaoxiong/user_dict.tsv"
fi

if pgrep -x fcitx5 >/dev/null 2>&1; then
  echo "==> 正在重启 fcitx5..."
  killall fcitx5 2>/dev/null || true
  sleep 1
  if [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]; then
    setsid fcitx5 -d >/dev/null 2>&1 < /dev/null || true
  fi
fi

echo "卸载完成。若「Fcitx5 配置」里仍残留小熊拼音条目，请在其中删除后重新登录。"
