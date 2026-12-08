# Android 外壳设计说明 (Phase 4)

## 1. 技术栈
- **系统框架**：`android.inputmethodservice.InputMethodService`
- **开发语言**：Kotlin + Jetpack Compose（或高性能自定义 `View`/`Canvas` 绘制软键盘，推荐按键层用自定义 `View` 保证多指连击零掉帧）
- **核心桥接**：`cargo-ndk` 编译 `core` 为 `libxiaoxiong_core.so` (`arm64-v8a` / `armeabi-v7a` / `x86_64`) + 轻量 JNI 胶水层

## 2. 编译 Rust Android 动态库

```bash
# 安装工具与目标架构
cargo install cargo-ndk
rustup target add aarch64-linux-android armv7-linux-androideabi x86_64-linux-android

# 导出到 Android 工程 jniLibs
cargo ndk -t arm64-v8a -t armeabi-v7a -t x86_64 \
  -o platforms/android/app/src/main/jniLibs \
  build --manifest-path core/Cargo.toml --release
```

## 3. 核心交互映射
- 软键盘按下字母键 -> JNI 调用 `xx_engine_process_key(engine, XX_KEY_CHAR, codepoint)`
- 读取返回 JSON 状态：
  - `preedit` 非空 -> `currentInputConnection?.setComposingText(state.preedit, 1)`
  - `committed_text` 非空 -> `currentInputConnection?.commitText(committed, 1)`
  - 候选列表刷新顶部横向候选条 (`CandidateBar`)
- `onFinishInputView()` -> 调用 `xx_engine_reset(engine)` 清理状态
