# 小熊拼音 (XiaoXiong Pinyin)

轻量级跨平台中文拼音输入法，目标支持 **macOS**、**Android**、**Windows 10** 与 **Ubuntu (Fcitx5)**。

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
│   ├── macos/                 # macOS InputMethodKit (Swift + AppKit)
│   ├── android/               # Android InputMethodService (Kotlin + JNI)
│   ├── windows/               # Windows 10 TSF COM DLL + 独立 UI/服务进程
│   └── ubuntu/                # Ubuntu Fcitx5 插件 (C++，链接 Rust 静态库)
└── docs/
    └── ARCHITECTURE.md        # 三端架构设计与分阶段开发路线图
```

## 当前状态

- **Rust 核心引擎**：已完成。全拼/简拼切分、模糊音与错字纠正、整句组词、状态机、C-ABI 与终端 CLI 测试工具；`cd core && cargo test` 全部通过。
- **macOS 端**：已完成。`InputMethodKit` 对接 `libxiaoxiong_core`，含候选窗、菜单设置与后台异步加载完整词库。
- **Windows 端**：已完成。TSF COM DLL 保持极简，引擎运行在独立 `XiaoXiongServer.exe` 进程中，经 Named Pipe 通信。
- **Ubuntu 端**：已完成。Fcitx5 C++ 插件直连 Rust 核心（候选窗走 Fcitx5 classicui，含异步加载完整词库、Shift 切中英、Ctrl+Shift+D 切双拼；构建时自带 KeyMap/JsonState 纯逻辑测试）。需 Ubuntu 22.04+ / Fcitx5 5.1，详见 [platforms/ubuntu/README.md](platforms/ubuntu/README.md)。
- **Android 端**：已完成。JNI 接入内核，含自绘键盘与候选栏；另有可选的云端语音输入（见下方隐私说明）。
- **词库**：`core/dicts/full.tsv`（约 55 万条）由 `scripts/import_rime_dict.py` 从 Rime 词表（如雾凇拼音 rime-ice）生成，该文件已 gitignore、不入库，构建/发版时随安装包分发；未生成时各端仅使用内置基础词库。

尚未实现：用户词库目前是本地 TSV 文件持久化（非 SQLite），无跨设备同步；双拼仅有全拼与小熊双拼（搜狗键位）；Ubuntu 端暂无 `.deb` 包与 CI 流水线。

## 快速验证（需先安装 Rust 工具链）

```bash
# 如未安装 Rust，先执行：
curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh

# 运行核心单元测试
cd core && cargo test

# 启动终端交互打字测试
cd core && cargo run --bin xx-cli

# 三端冒烟测试（本机适用项自动跳过不适用平台，结果分 PASS/FAIL/SKIP）
bash scripts/smoke_test.sh
```

## 安装

### macOS

1. 到 [Releases](../../releases) 下载最新的 `XiaoXiongPinyin-*-macos.zip` 并解压
2. 双击解压目录里的 `install.command`（首次运行若被系统拦截：右键 → 打开）
3. 系统设置 → 键盘 → 输入法 → 编辑 → + → 简体中文，添加「小熊拼音」
4. 若列表中没有，请注销并重新登录后再添加

### Windows

1. 到 [Releases](../../releases) 下载最新的 `XiaoXiongPinyin-*-windows.zip` 并解压
2. 右键 `install.bat` → 以管理员身份运行
3. 设置 → 时间和语言 → 语言和区域 → 中文（简体）→ 语言选项 → 键盘 → 添加键盘 → 「小熊拼音」
4. Shift 单击切换中英

### Ubuntu

```bash
sudo apt install build-essential cmake cargo rustc libfcitx5core-dev fcitx5 fcitx5-configtool
cd platforms/ubuntu && ./build.sh && ./install.sh   # 系统安装（或 ./install.sh --user 免 sudo）
im-config -n fcitx5                                  # 切换默认框架后注销重新登录
```

在「Fcitx5 配置」→ 输入法中添加「小熊拼音」；Ctrl+Space 切换输入法，Shift 单击切换中英。详见 [platforms/ubuntu/README.md](platforms/ubuntu/README.md)。

> 本项目为开源软件，macOS 包未做 Apple 公证。安装脚本会移除下载隔离标记，源码可自行审计。
>
> **隐私说明**：桌面端（macOS / Windows / Ubuntu）的拼音引擎全程本地运行，不联网。Android 端的云端语音是可选功能：未填写 API Key 时不会录音或上传；填写后，语音录音会发送到你配置的接口（默认硅基流动 SenseVoiceSmall），API Key 仅保存在本机应用私有目录（SharedPreferences）。词库随安装包分发。
