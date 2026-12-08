# 小熊拼音 (XiaoXiong Pinyin)

轻量级跨平台中文拼音输入法，目标支持 **macOS**、**Android** 与 **Windows 10**。

## 核心架构

采用 **「Rust 共享核心引擎 + 各端原生输入法外壳」** 的分层设计：

```text
xiaoxiongpinyin/
├── core/                      # Rust 共享输入法核心引擎 (零外部依赖起步)
│   ├── include/xiaoxiong.h    # 跨平台 C-ABI 头文件 (Swift / JNI / Win32 C++ 共用)
│   ├── dicts/starter.tsv      # 内置基础测试词库 (后续可扩展导入雾凇拼音等词表)
│   └── src/
│       ├── pinyin.rs          # 音节表、全拼切分、简拼匹配
│       ├── dict.rs            # 词库加载、词频索引、用户词频学习
│       ├── engine.rs          # 状态机 (按键处理、整句组词 DP、翻页、选词上屏)
│       ├── ffi.rs             # C-ABI 导出接口
│       └── bin/xx_cli.rs      # 终端交互式打字测试工具
├── platforms/
│   ├── macos/                 # macOS InputMethodKit (Swift + AppKit) 骨架
│   ├── android/               # Android InputMethodService (Kotlin + JNI) 规划与骨架
│   └── windows/               # Windows 10 TSF COM + 独立 UI 进程规划与骨架
└── docs/
    └── ARCHITECTURE.md        # 三端架构设计与分阶段开发路线图
```

## 开发阶段规划

1. **Phase 1（当前）**：Rust 核心引擎跑通（全拼/简拼切分 + 整句 DP 组词 + 状态机 + C-ABI + 终端 CLI 测试）。
2. **Phase 2（macOS 先行）**：使用 `InputMethodKit` 对接 `libxiaoxiong_core`，实现本机打字与候选窗。
3. **Phase 3（词库与能力增强）**：引入高词频开源词表、双拼方案（小鹤/自然码等）、模糊音、SQLite 用户词库持久化。
4. **Phase 4（Android 端）**：通过 JNI 接入内核，构建 `InputMethodService` 与 26 键/9 宫格软键盘 UI。
5. **Phase 5（Windows 10 端）**：实现 TSF (Text Services Framework) 轻量 COM DLL + IPC 独立候选窗进程。

## 快速验证（需先安装 Rust 工具链）

```bash
# 如未安装 Rust，先执行：
curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh

# 运行核心单元测试
cd core && cargo test

# 启动终端交互打字测试
cd core && cargo run --bin xx-cli
```
