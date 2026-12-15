# 小熊拼音 — Ubuntu 客户端 (Fcitx5)

基于 Fcitx5 的 Linux 输入法插件：C++ 外壳经 C-ABI 调用 Rust 共享核心
`core/`（见 [xiaoxiong.h](../../core/include/xiaoxiong.h)），与 macOS / Windows /
Android 三端共用同一引擎。与其它端相同，拼音引擎全程本地运行，不联网。

## 适用环境

- Ubuntu 22.04+（验证目标为 Ubuntu 24.04 自带的 Fcitx5 5.1）
- 桌面会话：X11 与 Wayland 均可（Wayland 下请确认应用支持 text-input 协议；
  个别仅支持旧 XIM 的老应用可能看不到候选窗，属 Fcitx5 本身限制）

## 一、安装依赖

```bash
sudo apt install build-essential cmake cargo rustc libfcitx5core-dev fcitx5 fcitx5-configtool
```

## 二、构建

```bash
cd platforms/ubuntu && ./build.sh
```

`build.sh` 依次：编译 Rust 核心静态库 → 编译 Fcitx5 插件 `libxiaoxiong.so` →
运行外壳纯逻辑测试（`tests/LogicTest.cpp`，覆盖按键映射与 JSON 状态解析）→
组装暂存目录 `build/stage/`。完整词库 `core/dicts/full.tsv` 若存在会一并打包，
不存在时仅使用核心内置基础词库（可先运行 `scripts/import_rime_dict.py` 生成）。

## 三、安装

系统级安装（推荐，需 sudo）：

```bash
./install.sh            # 或 ./install.sh --system
```

用户级安装（免 sudo，装到 `~/.local`，插件 `.so` 以绝对路径注册）：

```bash
./install.sh --user
```

卸载：`./uninstall.sh` / `./uninstall.sh --user`（加 `--purge` 同时删除用户词频文件）。

## 四、启用输入法

Ubuntu 默认框架是 IBus，需先切换到 Fcitx5，然后注销重新登录：

```bash
im-config -n fcitx5
```

重新登录后打开「Fcitx5 配置」→「输入法」→ 添加「小熊拼音」并移到首位。
在 GNOME 设置 → 键盘 → 输入源里也能看到它（前提是默认框架已切到 Fcitx5）。

## 五、使用与配置

- `Ctrl+Space`：在输入法间切换（Fcitx5 默认全局键）。
- `Shift` 单击：组词中按一次切换中/英（松开 Shift 且中间无其他键），与
  macOS/Windows 端一致。
- 组词状态：数字键选候选、`-`/`=` 或 `PgUp`/`PgDn` 翻页、方向键移动高亮、
  `Esc` 取消组词；上屏后联想词按 `1-5` 选词，任意其他键自动收起联想。
- `Ctrl+Shift+D`：切换全拼 / 小熊双拼（搜狗键位）。
- 大写英文：CapsLock 透传；Ctrl/Alt 组合键透传给应用快捷键。

配置项在「Fcitx5 配置」的小熊拼音设置页（或 `~/.config/fcitx5/conf/xiaoxiong.conf`）：
每页候选数（1-9）、双拼方案、模糊音位掩码（默认 `0xFF`：zh/z、ch/c、sh/s、
an/ang、en/eng、in/ing、ian/iang、uan/uang 开，n/l、f/h、r/l 关，与核心默认一致）。

## 文件与数据位置

| 用途 | 系统级安装 | 用户级安装 |
| --- | --- | --- |
| 插件 `.so` | `/usr/lib/x86_64-linux-gnu/fcitx5/libxiaoxiong.so` | `~/.local/lib/fcitx5/libxiaoxiong.so` |
| 插件/输入法注册 | `/usr/share/fcitx5/{addon,inputmethod}/xiaoxiong.conf` | `~/.local/share/fcitx5/{addon,inputmethod}/xiaoxiong.conf` |
| 完整词库 | `/usr/share/xiaoxiong/full.tsv` | `~/.local/share/xiaoxiong/full.tsv` |
| 用户词频（自学习） | `~/.local/share/xiaoxiong/user_dict.tsv` | 同左 |

词库查找顺序：环境变量 `XIAOXIONG_DICT_PATH` → 用户数据目录 → 系统目录。
引擎先用内置词库启动，后台异步加载完整词库，空闲时无缝切换（与 macOS 端一致）。

## 目录结构

```text
platforms/ubuntu/
├── CMakeLists.txt          # Fcitx5 插件构建与安装布局（前缀 /usr）
├── build.sh                # 构建核心 + 插件 + 跑逻辑测试 + 组装 stage/
├── install.sh              # 系统级（默认）/ 用户级（--user）安装
├── uninstall.sh            # 对应卸载（--purge 删除用户词频）
├── conf/
│   ├── xiaoxiong.addon.conf           # Fcitx5 Addon 注册
│   ├── xiaoxiong.inputmethod.conf     # 输入法条目注册
│   └── fcitx-xiaoxiong.svg            # 图标
├── src/
│   ├── XiaoXiongEngine.{h,cpp}   # Fcitx5 引擎外壳：按键分发、候选窗、异步词库
│   ├── KeyMap.h                  # Fcitx5 按键 → 核心按键纯映射（可单测）
│   └── JsonState.{h,cpp}         # 核心状态 JSON 解析（UTF-8）
└── tests/LogicTest.cpp           # KeyMap + JsonState 纯逻辑测试
```

## 说明与限制

- 单引擎共享模型：所有输入框共用一个核心实例，切换焦点会丢弃未上屏的组词
  （与 macOS/Windows 端一致）。
- 候选窗由 Fcitx5 的 classicui 插件渲染，需保留默认启用 classicui；
  切换到只走 kimpanel 的环境时候选可能不显示。
- 暂无 `.deb` 包与 CI 流水线；如需分发可用 `cmake --install build` 的
  产物自行打 deb（注意插件 `.so` 必须落在 Fcitx5 的系统 addon 目录，
  构建时已通过 `-DCMAKE_INSTALL_PREFIX=/usr` 保证）。
