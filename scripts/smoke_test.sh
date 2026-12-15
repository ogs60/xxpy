#!/usr/bin/env bash
# 小熊拼音冒烟测试：Rust 核心单元测试 + 三端外壳构建验证（本机适用项）+ 源码清单静态检查。
#
# 用法：
#   bash scripts/smoke_test.sh                # 跑本机所有适用项
#   bash scripts/smoke_test.sh --core         # 只跑核心单元测试
#   bash scripts/smoke_test.sh --macos        # 只跑 macOS 外壳构建（需 Darwin）
#   bash scripts/smoke_test.sh --android      # 只跑 Android 构建（需 cargo-ndk + NDK + gradle，缺一则 SKIP）
#   bash scripts/smoke_test.sh --windows      # 只跑 Windows 构建（需 Windows + MSVC，缺一则 SKIP）
#   bash scripts/smoke_test.sh --ubuntu       # 只跑 Ubuntu/Fcitx5 构建（需 Linux + cargo + cmake + libfcitx5core-dev，缺一则 SKIP）
#   bash scripts/smoke_test.sh --static       # 只跑静态检查（任意平台可跑）
#
# 退出码：存在 FAIL 时为 1；SKIP 不影响退出码。
# 可选环境变量：CARGO_TARGET_DIR 透传给 cargo（默认用 core/target）。

set -uo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
CORE_DIR="$ROOT_DIR/core"
MACOS_DIR="$ROOT_DIR/platforms/macos"
ANDROID_DIR="$ROOT_DIR/platforms/android"
WINDOWS_DIR="$ROOT_DIR/platforms/windows"
UBUNTU_DIR="$ROOT_DIR/platforms/ubuntu"

PASS_N=0; FAIL_N=0; SKIP_N=0
pass() { PASS_N=$((PASS_N+1)); echo "  PASS  $1"; }
fail() { FAIL_N=$((FAIL_N+1)); echo "  FAIL  $1"; }
skip() { SKIP_N=$((SKIP_N+1)); echo "  SKIP  $1（$2）"; }

WANT_CORE=1; WANT_MACOS=1; WANT_ANDROID=1; WANT_WINDOWS=1; WANT_UBUNTU=1; WANT_STATIC=1
if [ $# -gt 0 ]; then
  WANT_CORE=0; WANT_MACOS=0; WANT_ANDROID=0; WANT_WINDOWS=0; WANT_UBUNTU=0; WANT_STATIC=0
  for a in "$@"; do
    case "$a" in
      --core) WANT_CORE=1 ;;
      --macos) WANT_MACOS=1 ;;
      --android) WANT_ANDROID=1 ;;
      --windows) WANT_WINDOWS=1 ;;
      --ubuntu) WANT_UBUNTU=1 ;;
      --static) WANT_STATIC=1 ;;
      -h|--help) sed -n '2,21p' "$0"; exit 0 ;;
      *) echo "未知参数: $a（支持 --core --macos --android --windows --ubuntu --static）" >&2; exit 2 ;;
    esac
  done
fi

# cargo：优先 PATH，其次 ~/.cargo/bin
CARGO=""
if command -v cargo >/dev/null 2>&1; then CARGO=cargo;
elif [ -x "$HOME/.cargo/bin/cargo" ]; then CARGO="$HOME/.cargo/bin/cargo"; fi

# ---------------- 静态检查（任意平台） ----------------
run_static() {
  echo "== 静态检查 =="
  # Windows：src 下每个 .cpp 都必须登记在 CMakeLists，避免拆分后漏加源文件
  local missing=0 f b
  for f in "$WINDOWS_DIR"/src/*.cpp; do
    b="$(basename "$f")"
    if ! grep -q "src/$b" "$WINDOWS_DIR/CMakeLists.txt"; then
      echo "  FAIL  windows: $b 未登记在 CMakeLists.txt"; missing=1
    fi
  done
  [ "$missing" -eq 0 ] && pass "windows: CMakeLists 覆盖 src/*.cpp 全部源文件"
  for f in TextServiceInternal.h TextServiceComHelpers.h dllmain.cpp exports.def; do
    [ -f "$WINDOWS_DIR/src/$f" ] && pass "windows: src/$f 存在" || fail "windows: src/$f 缺失"
  done
  # macOS：每个 Swift 源文件都必须被 build.sh 编译
  missing=0
  for f in "$MACOS_DIR"/Sources/*.swift; do
    b="$(basename "$f")"
    if ! grep -q "$b" "$MACOS_DIR/build.sh"; then
      echo "  FAIL  macos: $b 未被 build.sh 编译"; missing=1
    fi
  done
  [ "$missing" -eq 0 ] && pass "macos: build.sh 覆盖 Sources/*.swift 全部源文件"
  [ -f "$MACOS_DIR/Info.plist" ] && pass "macos: Info.plist 存在" || fail "macos: Info.plist 缺失"
  # Android：输入法服务注册与 JNI 胶水存在
  local manifest="$ANDROID_DIR/app/src/main/AndroidManifest.xml"
  if grep -q "BIND_INPUT_METHOD" "$manifest" 2>/dev/null; then
    pass "android: AndroidManifest 注册 BIND_INPUT_METHOD"
  else fail "android: AndroidManifest 缺少 BIND_INPUT_METHOD"; fi
  for f in "app/src/main/res/xml/method.xml" \
           "app/src/main/cpp/xiaoxiong_jni.cpp" \
           "app/src/main/java/com/xiaoxiong/inputmethod/pinyin/XiaoXiongIMEService.kt"; do
    [ -f "$ANDROID_DIR/$f" ] && pass "android: $f 存在" || fail "android: $f 缺失"
  done
  # Ubuntu：src 下每个 .cpp 都必须登记在 CMakeLists，避免漏加源文件
  missing=0
  for f in "$UBUNTU_DIR"/src/*.cpp; do
    b="$(basename "$f")"
    if ! grep -q "src/$b" "$UBUNTU_DIR/CMakeLists.txt"; then
      echo "  FAIL  ubuntu: $b 未登记在 CMakeLists.txt"; missing=1
    fi
  done
  [ "$missing" -eq 0 ] && pass "ubuntu: CMakeLists 覆盖 src/*.cpp 全部源文件"
  for f in conf/xiaoxiong.addon.conf conf/xiaoxiong.inputmethod.conf \
           tests/LogicTest.cpp build.sh install.sh uninstall.sh README.md; do
    [ -f "$UBUNTU_DIR/$f" ] && pass "ubuntu: $f 存在" || fail "ubuntu: $f 缺失"
  done
  if grep -q "libxiaoxiong" "$UBUNTU_DIR/conf/xiaoxiong.addon.conf" 2>/dev/null; then
    pass "ubuntu: addon 注册指向 libxiaoxiong"
  else fail "ubuntu: addon 注册缺少 libxiaoxiong"; fi
  # 核心词库
  [ -s "$CORE_DIR/dicts/starter.tsv" ] && pass "core: 内置 starter.tsv 非空" || fail "core: starter.tsv 缺失或为空"
}

# ---------------- Rust 核心 ----------------
run_core() {
  echo "== Rust 核心单元测试 =="
  if [ -z "$CARGO" ]; then skip "core cargo test" "未找到 cargo，请先安装 Rust 工具链"; return; fi
  if "$CARGO" test --manifest-path "$CORE_DIR/Cargo.toml" 2>&1 | tail -n 5; then
    pass "core: cargo test"
  else
    fail "core: cargo test"
  fi
}

# ---------------- macOS 外壳 ----------------
run_macos() {
  echo "== macOS 外壳构建 =="
  if [ "$(uname -s)" != "Darwin" ]; then skip "macos build" "非 Darwin 平台"; return; fi
  if ! bash "$MACOS_DIR/build.sh" > /tmp/xiaoxiong-macos-smoke.log 2>&1; then
    fail "macos: build.sh（日志 /tmp/xiaoxiong-macos-smoke.log）"; tail -n 15 /tmp/xiaoxiong-macos-smoke.log; return
  fi
  pass "macos: build.sh"
  local app="$MACOS_DIR/build/XiaoXiongPinyin.app"
  [ -x "$app/Contents/MacOS/XiaoXiongPinyin" ] && pass "macos: 可执行文件存在" || fail "macos: 可执行文件缺失"
  [ -f "$app/Contents/Info.plist" ] && pass "macos: bundle 内 Info.plist 存在" || fail "macos: bundle 内 Info.plist 缺失"
  if [ -f "$CORE_DIR/dicts/full.tsv" ]; then
    [ -f "$app/Contents/Resources/full.tsv" ] && pass "macos: 完整词库已打包进 bundle" || fail "macos: full.tsv 未打包进 bundle"
  else
    skip "macos: 完整词库打包" "core/dicts/full.tsv 不存在，仅基础词库"
  fi
  if codesign --verify --deep --strict "$app" 2>/dev/null; then
    pass "macos: codesign 校验"
  else fail "macos: codesign 校验"; fi
}

# ---------------- Android 外壳 ----------------
run_android() {
  echo "== Android 外壳构建 =="
  local missing=""
  [ -n "$CARGO" ] && "$CARGO" ndk --version >/dev/null 2>&1 || missing="$missing cargo-ndk"
  local sdk="${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}"
  [ -d "$sdk/ndk" ] || missing="$missing NDK"
  { [ -x "$ANDROID_DIR/gradlew" ] || command -v gradle >/dev/null 2>&1; } || missing="$missing gradle"
  command -v java >/dev/null 2>&1 || missing="$missing java"
  if [ -n "$missing" ]; then skip "android build" "缺:$missing（可用 --static 做静态检查，或用 CI 的 android-package workflow）"; return; fi
  if ANDROID_SDK_ROOT="$sdk" bash "$ANDROID_DIR/build.sh" > /tmp/xiaoxiong-android-smoke.log 2>&1 \
     && [ -f "$ANDROID_DIR/app/build/outputs/apk/debug/app-debug.apk" ]; then
    pass "android: build.sh（APK 已生成）"
  else
    fail "android: build.sh（日志 /tmp/xiaoxiong-android-smoke.log）"; tail -n 15 /tmp/xiaoxiong-android-smoke.log
  fi
}

# ---------------- Windows 外壳 ----------------
run_windows() {
  echo "== Windows 外壳构建 =="
  case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) : ;;
    *) skip "windows build" "非 Windows 平台（在 Windows 上重跑本脚本，或用 CI 的 windows-package workflow）"; return ;;
  esac
  command -v cmake >/dev/null 2>&1 || { skip "windows build" "未找到 cmake"; return; }
  local bdir="$WINDOWS_DIR/build-smoke"
  if cmake -S "$WINDOWS_DIR" -B "$bdir" -A x64 -DXX_BUILD_SERVER=OFF > /tmp/xiaoxiong-windows-smoke.log 2>&1 \
     && cmake --build "$bdir" --config Release --target XiaoXiongPinyin >> /tmp/xiaoxiong-windows-smoke.log 2>&1 \
     && [ -f "$bdir/Release/XiaoXiongPinyin.dll" ]; then
    pass "windows: cmake 构建 TSF DLL"
  else
    fail "windows: cmake 构建 TSF DLL（日志 /tmp/xiaoxiong-windows-smoke.log）"; tail -n 15 /tmp/xiaoxiong-windows-smoke.log
  fi
}

# ---------------- Ubuntu (Fcitx5) 外壳 ----------------
run_ubuntu() {
  echo "== Ubuntu 外壳构建 =="
  if [ "$(uname -s)" != "Linux" ]; then skip "ubuntu build" "非 Linux 平台（在 Ubuntu 上重跑本脚本）"; return; fi
  local missing=""
  [ -n "$CARGO" ] || missing="$missing cargo"
  command -v cmake >/dev/null 2>&1 || missing="$missing cmake"
  { [ -f /usr/include/Fcitx5/Core/fcitx/inputmethodengine.h ] || [ -f /usr/include/fcitx/inputmethodengine.h ]; } || missing="$missing libfcitx5core-dev"
  if [ -n "$missing" ]; then skip "ubuntu build" "缺:$missing（安装：sudo apt install cargo cmake libfcitx5core-dev）"; return; fi
  if ! bash "$UBUNTU_DIR/build.sh" > /tmp/xiaoxiong-ubuntu-smoke.log 2>&1; then
    fail "ubuntu: build.sh（日志 /tmp/xiaoxiong-ubuntu-smoke.log）"; tail -n 15 /tmp/xiaoxiong-ubuntu-smoke.log; return
  fi
  pass "ubuntu: build.sh（含逻辑测试）"
  [ -f "$UBUNTU_DIR/build/libxiaoxiong.so" ] && pass "ubuntu: libxiaoxiong.so 已生成" || fail "ubuntu: libxiaoxiong.so 缺失"
  [ -f "$UBUNTU_DIR/build/stage/share/fcitx5/addon/xiaoxiong.conf" ] && pass "ubuntu: stage 含 addon 注册" || fail "ubuntu: stage 缺 addon 注册"
  [ -f "$UBUNTU_DIR/build/stage/share/fcitx5/inputmethod/xiaoxiong.conf" ] && pass "ubuntu: stage 含输入法注册" || fail "ubuntu: stage 缺输入法注册"
}

[ "$WANT_STATIC" -eq 1 ] && run_static
[ "$WANT_CORE" -eq 1 ] && run_core
[ "$WANT_MACOS" -eq 1 ] && run_macos
[ "$WANT_ANDROID" -eq 1 ] && run_android
[ "$WANT_WINDOWS" -eq 1 ] && run_windows
[ "$WANT_UBUNTU" -eq 1 ] && run_ubuntu

echo "== 结果：PASS=$PASS_N FAIL=$FAIL_N SKIP=$SKIP_N =="
[ "$FAIL_N" -eq 0 ]
