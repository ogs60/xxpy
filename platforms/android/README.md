# 小熊拼音 Android 端

## 1. 功能清单（v1）
- **核心桥接（JNI + C++）**：[xiaoxiong_jni.cpp](src/main/cpp/xiaoxiong_jni.cpp) 与 [EngineBridge.kt](app/src/main/java/com/xiaoxiong/inputmethod/pinyin/EngineBridge.kt)，启动时先以内置词库秒开，后台异步解压并加载 `assets/full.tsv`（55 万词库），用户自学习词库持久化于应用私有目录 `filesDir/user_dict.tsv`。
- **26 键全拼与双页符号键盘**：[KeyboardView.kt](app/src/main/java/com/xiaoxiong/inputmethod/pinyin/KeyboardView.kt) 自绘 Canvas 键盘，支持中/英切换、拼音分词 `'`、双指快打防丢键、按键浮泡预览、长按连续删字、触感反馈与数字/符号双页切换。
- **候选栏与联想栏**：[CandidateBarView.kt](app/src/main/java/com/xiaoxiong/inputmethod/pinyin/CandidateBarView.kt) 支持横向滑动选词、展开 4 列候选面板（`⌄`）以及上屏后下一词联想点击上屏。
- **引导配置页**：[MainActivity.kt](app/src/main/java/com/xiaoxiong/inputmethod/pinyin/MainActivity.kt) 提供一键跳转系统输入法启用页、弹出输入法切换器与内置测试输入框。

## 2. 本地编译（需 Android NDK + cargo-ndk + JDK 17）

```bash
# 首次安装交叉编译工具链
cargo install cargo-ndk
rustup target add aarch64-linux-android armv7-linux-androideabi x86_64-linux-android

# 一键打包 Debug APK
./platforms/android/build.sh
```

也可以直接用 **Android Studio** 打开 `platforms/android/`（先执行 `cargo ndk ...` 生成 `jniLibs`）。

## 3. 云端打包
仓库已配置 `.github/workflows/android-package.yml`，可在 GitHub Actions 中手动触发 `Android Package` 直接生成可安装的 `.apk`。
