#!/usr/bin/env bash
# 打包小熊拼音 Ubuntu (Fcitx5) .deb。
# 用法: ./package_deb.sh [版本号]   例: ./package_deb.sh 0.1.0（默认取 addon 版本 0.1.0）
# 前提: 无（脚本自动运行 build.sh）；core/dicts/full.tsv 存在时一并打包。
set -euo pipefail

UBUNTU_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT_DIR="$(cd "$UBUNTU_DIR/../.." && pwd)"
BUILD_DIR="$UBUNTU_DIR/build"
VERSION="${1:-0.1.0}"
ARCH="$(dpkg --print-architecture)"
PKG_NAME="xiaoxiong-pinyin"
OUT_DIR="$ROOT_DIR/build"
DEB="$OUT_DIR/${PKG_NAME}_${VERSION}_${ARCH}.deb"

# 每次都重新走一遍 build.sh（增量构建很快）：CMake 的安装列表在配置期就决定，
# full.tsv 是否存在会影响它是否被装进包，所以不能只在缺 .so 时才构建。
bash "$UBUNTU_DIR/build.sh"

STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE"' EXIT

echo "==> 用 DESTDIR 安装到暂存目录（标准多架构布局）..."
DESTDIR="$STAGE" cmake --install "$BUILD_DIR" --prefix /usr >/dev/null
PLUGIN="$STAGE/usr/lib/$ARCH-linux-gnu/fcitx5/libxiaoxiong.so"
# 兜底兼容非标准 addon 目录
if [ ! -f "$PLUGIN" ]; then
  PLUGIN="$(find "$STAGE" -name libxiaoxiong.so | head -n 1)"
fi
if [ ! -f "$PLUGIN" ]; then
  echo "错误：暂存目录里找不到 libxiaoxiong.so" >&2
  exit 1
fi

mkdir -p "$STAGE/DEBIAN" "$OUT_DIR"
cat > "$STAGE/DEBIAN/control" <<EOF
Package: $PKG_NAME
Version: $VERSION
Architecture: $ARCH
Maintainer: XiaoXiong Pinyin contributors
Depends: fcitx5 (>= 5.1)
Description: XiaoXiong Pinyin (Fcitx5)
 Lightweight Chinese Pinyin input method for Fcitx5 (Rust core).
 Install, then run: im-config -n fcitx5 and re-login, then add
 XiaoXiong Pinyin in Fcitx5 configuration.
EOF

echo "==> 计算插件动态依赖（dpkg-shlibdeps）..."
# dpkg-shlibdeps 只认 debian/control（小写）且要求首段是 Source 段，
# 打包暂存只有 DEBIAN/control（二进制段），故临时拼一份源码段在前面
mkdir -p "$STAGE/debian"
{
  printf 'Source: %s\nMaintainer: XiaoXiong Pinyin contributors\n\n' "$PKG_NAME"
  cat "$STAGE/DEBIAN/control"
} > "$STAGE/debian/control"
SHLIB_DEPENDS="$(
  cd "$STAGE" && dpkg-shlibdeps -O -l"$(dirname "$PLUGIN")" "$PLUGIN" 2>/tmp/xiaoxiong-shlibdeps.log \
    | sed 's/^shlibs:Depends=//' || true
)"
rm -rf "$STAGE/debian"
if [ -n "$SHLIB_DEPENDS" ]; then
  # 拼进 Depends 首行之后（fcitx5 本体由人工声明，shlibs 不含）
  sed -i "s|^Depends:.*|Depends: fcitx5 (>= 5.1), $SHLIB_DEPENDS|" "$STAGE/DEBIAN/control"
else
  echo "警告：dpkg-shlibdeps 无输出，保留人工 Depends" >&2
  cat /tmp/xiaoxiong-shlibdeps.log >&2 || true
fi

# 延用 root 属组打包；fakeroot 不可用时 dpkg-deb --root-owner-group 兜底
echo "==> 打包: $DEB"
dpkg-deb --build --root-owner-group "$STAGE" "$DEB"

echo ""
echo "打包完成: $DEB"
sha256sum "$DEB"
dpkg-deb -I "$DEB" | sed -n '1,/^$/p'
echo "安装: sudo apt install $DEB"
