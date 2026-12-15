# 小熊拼音跨平台技术架构 (Architecture)

## 1. 为什么采用「Rust 内核 + 原生外壳」

Windows 10、macOS、Android 和 Ubuntu 的系统输入法机制完全不同，不存在跨平台通用的 UI 或系统输入法钩子框架：

| 平台 | 系统输入法框架 | 外壳语言 | 核心交互方式 | 关键注意点 |
| :--- | :--- | :--- | :--- | :--- |
| **macOS** | InputMethodKit (`IMKInputController`) | Swift / AppKit | `.app` Bundle 驻留 `~/Library/Input Methods` | 候选窗必须使用不抢焦点的 `NSPanel` (`nonactivatingPanel`) |
| **Android** | `InputMethodService` | Kotlin | JNI 调用 `.so` (`aarch64`/`armv7`/`x86_64`) | 需自绘软键盘并处理多指触摸防误触、键盘高度与光标兼容 |
| **Windows 10** | TSF (Text Services Framework) | C++ / Win32 | In-process COM DLL 注入宿主进程 + IPC UI | 宿主含 UWP 沙箱，DLL 需极简防崩溃，候选窗由独立进程绘制 |
| **Ubuntu** | Fcitx5 Addon (`InputMethodEngine`) | C++ | `libxiaoxiong.so` 插件直连 Rust 静态库，候选窗走 classicui | `.so` 必须装到 Fcitx5 系统 addon 目录；Ubuntu 默认框架是 IBus，需先 `im-config -n fcitx5` |

因此，将**拼音解析、词库检索、组词算法、用户词频、状态机**全部下沉到 Rust `core`，通过标准 C-ABI (`core/include/xiaoxiong.h`) 对外暴露，是维护成本最低、安全性最高的方案。

---

## 2. Rust 核心引擎 (`core`) 设计

### 2.1 模块职责

- **`pinyin.rs`（音节切分器）**：
  - 维护标准普通话 ~410 个合法全拼无调音节表。
  - 提供输入串切分图（DAG / 动态规划切分）：支持完整音节匹配、尾音节前缀匹配（如输入 `pin y` 中的 `y`），以及简拼首字母匹配（如 `zg` -> `zhong guo`、`xxy` -> `xiao xiong yin`）。
  - 支持手动分词符 `'`（如 `xi'an` 强制切分为 `xi` + `an`）。
- **`dict.rs`（词库与用户学习）**：
  - 启动时解析轻量 TSV 词表（格式：`词条<TAB>空格分隔拼音<TAB>词频`），支持嵌入式默认词库 + 外部文件扩展加载。
  - 现状：完整词表 `full.tsv`（约 55 万条，由雾凇拼音等 Rime 词表经 `scripts/import_rime_dict.py` 生成）以外部文件形式加载，启动时在内存中建立索引；用户自造词与调频存入本地 TSV 文件并原子写入。后续演进：二进制 Trie / FST + 内存映射压缩内存占用；用户词库迁入 SQLite 并支持增量同步导出。
- **`engine.rs`（组词与输入法状态机）**：
  - **整句组词（Viterbi / DP）**：对切分得到的音节 DAG 查找所有匹配的词条，基于词频得分（Log-probability / 加权评分）选出最佳整句组合作为首选候选，同时保留首音节多字词和单字候选。
  - **状态管理**：维护原始输入串 (`raw_input`)、当前页候选列表、页码、光标选中态、中/英模式，以及上屏后的词频自学习（用户选词后自动提升该词权重）。
- **`ffi.rs`（C-ABI 接口层）**：
  - 导出 `xx_engine_new`、`xx_engine_free`、`xx_process_key`、`xx_reset`、`xx_state_json`、`xx_free_string` 等稳定 C 函数。
  - 统一使用 UTF-8 JSON 交换状态快照，前期避免各端维护复杂 C 结构体内存布局；性能敏感场景也可按需补充零拷贝 C getter。

---

## 3. 各端接入方案

### 3.1 macOS (`platforms/macos`)
1. 将 `core` 编译为静态库 `libxiaoxiong_core.a`（支持 Universal Binary: `x86_64` + `arm64`）。
2. Swift 工程通过 `Bridging-Header.h` 引入 `core/include/xiaoxiong.h`。
3. `XiaoXiongInputController` 继承 `IMKInputController`：
   - 重写 `handle(_ event: NSEvent!, client sender: Any!) -> Bool`。
   - 将按键转为按键码发给 `xx_process_key`。
   - 根据 `xx_state_json` 返回的 `preedit` 更新客户端内联预编辑文本 (`setMarkedText`)，若有 `committed_text` 则调用 `insertText` 上屏，并刷新悬浮 `CandidateWindow`。

### 3.2 Android (`platforms/android`)
1. 使用 `cargo-ndk` 将 `core` 编译为 `libxiaoxiong_core.so` 放入 `app/src/main/jniLibs/<abi>/`。
2. 编写一个极薄的 C/C++ JNI 胶水文件（约 60 行），将 `xx_engine_*` 映射到 Kotlin `external fun`。
3. `XiaoXiongIMEService : InputMethodService`：
   - 渲染候选词条栏（RecyclerView / HorizontalScrollView）与 26 键 / 9 宫格键盘视图。
   - 通过 `currentInputConnection.setComposingText` / `commitText` 同步输入状态。

### 3.3 Windows 10 (`platforms/windows`)
1. **TSF COM DLL（轻量宿主注入层）**：
   - 仅负责实现 `ITfTextInputProcessorEx`、`ITfKeyEventSink` 与文本编辑会话 `ITfEditSession`。
   - **关键设计**：不在 TSF DLL 内直接渲染复杂 UI，而是通过 Named Pipe / 共享内存与后台独立 UI 进程通信（避免 UWP 沙箱权限问题及宿主崩溃风险）。
2. **独立服务/UI 进程**：
   - 持有 `xiaoxiong_core.dll` 实例，接收来自 TSF DLL 的按键事件并返回预编辑串、上屏文本；同时使用 DirectWrite / Win32 Layered Window 渲染高 DPI 候选窗。

### 3.4 Ubuntu (`platforms/ubuntu`)
1. 使用 `cargo build --release --lib` 生成 `libxiaoxiong_core.a`，CMake 链接 Fcitx5::Core 生成插件 `libxiaoxiong.so`（前缀固定 `/usr`，保证 `FCITX_INSTALL_*` 指向 Fcitx5 实际搜索的系统目录）。
2. `XiaoXiongEngine : fcitx::InputMethodEngine` 持有单个共享核心实例（内置词库启动 + 后台线程异步加载 `full.tsv`，空闲时替换，与 macOS EngineService 同模式）；`keyEvent` 先用 `xx_engine_will_consume_key` 预判、消费后用 `xx_engine_process_key` 的状态 JSON 刷新 `InputPanel` 的 preedit/clientPreedit 与自定义 `CandidateList`（当前页词条，翻页/移位回核心走 PAGE_DOWN/SELECT_NEXT 后重填，UI 滚轮不绕过核心页码）。
3. 按键约定与三端一致：Shift 单击切中英、Ctrl+Shift+D 切双拼、CapsLock 与 Ctrl/Alt 透传；`KeyMap.h` 为纯映射逻辑并有单测（`tests/LogicTest.cpp`）。
4. 注册文件：`conf/xiaoxiong.addon.conf`（Addon，OnDemand）与 `conf/xiaoxiong.inputmethod.conf`（输入法条目，LangCode=zh_CN），系统级装到 `/usr/share/fcitx5/{addon,inputmethod}/`，用户级（`install.sh --user`）装到 `~/.local/share/fcitx5/` 且插件 Library 写绝对路径。

---

## 4. 下一步演进重点

1. **词库紧凑化**：`full.tsv` 已由脚本从 `rime-ice` 生成并接入三端；后续可转为二进制紧凑格式，进一步压缩内存与加载时间。
2. **双拼与模糊音**：模糊音已实现；双拼目前仅全拼与小熊双拼（搜狗键位），如需小鹤/自然码/微软方案，在 `pinyin.rs` 增加音节映射表即可。
3. **跨端词库同步**：基于用户词频增量日志（Append-only JSONL / CRDT），通过 WebDAV 或云存储实现 Win10 / macOS / Android / Ubuntu 四端自造词同步（尚未实现）。
4. **Ubuntu 分发**：为 Fcitx5 插件增加 `.deb` 打包与 GitHub Actions 构建流水线（参照 android/windows 的 package workflow）。
