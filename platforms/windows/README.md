# Windows 10 外壳设计说明 (Phase 5)

## 1. 为什么必须采用「轻量 TSF DLL + 独立 UI 进程」
Windows 10 下输入法基于 **TSF (Text Services Framework)**，以 COM DLL 形式被系统直接加载到**每一个目标应用进程**（记事本、浏览器、微信、UWP 应用等）中：
- UWP / AppContainer 沙箱会限制进程内直接弹窗和读写用户目录。
- 宿主的进程架构可能同时存在 `x86` 和 `x64`。
- 如果引擎和 UI 全塞在 TSF DLL 内，一旦有 Bug 会导致目标应用崩溃，且卸载升级极易被文件锁死。

## 2. 推荐拆分架构

```text
[目标应用进程 (x64/x86)]
   └── XiaoXiongTSF.dll (极简 C++ COM)
          ├── ITfTextInputProcessorEx
          ├── ITfKeyEventSink (拦截按键)
          └── ITfEditSession  (更新 Composition 预编辑串与上屏文本)
                 │
                 │  Named Pipe (极低延迟 IPC)
                 ▼
[独立后台服务与 UI 进程 (XiaoXiongServer.exe)]
   ├── 持有 xiaoxiong_core.dll (Rust 内核 + 词库读写)
   └── DirectWrite / Win32 Layered Window (自绘高 DPI 候选窗)
```

## 3. 编译 Rust Windows DLL

在 Windows (MSVC) 环境执行：

```powershell
cargo build --manifest-path core/Cargo.toml --release
# 产物: core\target\release\xiaoxiong_core.dll 与 xiaoxiong_core.dll.lib
# 头文件: core\include\xiaoxiong.h
```

后续建议：
- TSF DLL 同时编译 `x64` 与 `x86` 两个版本（供 32 位老程序兼容）。
- 独立 UI 进程只需 `x64` 一份，统一管理词库、设置界面与候选框渲染。

## 4. 实现状态（v1，进程内 TSF DLL）

已实现单 DLL 进程内版本（未拆独立 UI 进程，架构取舍见下）：

- `src/TextService.cpp`：ITfTextInputProcessor + ITfKeyEventSink + composition 管理，
  按键映射到核心 C-ABI（字母/数字选词/空格/回车/Esc/退格/`-` `=` 与 PgUp/PgDn 翻页/
  方向键选词/Shift 单击切换中英/联想数字选词/中文标点由核心映射）。
- `src/CandidateWindow.cpp`：自绘候选窗，高亮当前候选，显示页码；联想模式显示 associations。
- `src/JsonState.cpp`：手写 JSON 解析器（无第三方依赖），解析核心状态。
- `src/dllmain.cpp`：COM 类工厂 + 注册/注销（CLSID {60784724-18E6-42B0-BEAF-58268A3EA1DC}，
  Profile {291E3A15-336F-47B2-A408-DF6ACDD71CD4}，语言 0x0804）。
- 词库：DLL 同目录 `full.tsv` 存在则自动加载；用户词库 `%APPDATA%\XiaoXiongPinyin\user.tsv`。
- 隐私：无网络代码、无输入日志。

构建与安装（Windows，x64）：

```bat
build.bat          :: cargo 构建核心 + CMake 编译 XiaoXiongPinyin.dll
install.bat        :: 管理员运行：拷到 %ProgramFiles%\XiaoXiongPinyin 并 regsvr32
uninstall.bat      :: 管理员运行：注销并删除
```

已知限制（v1）：仅 x64（32 位程序里不可用）；无图标资源；候选窗为固定字号、
未做 DPI 缩放；未拆独立 UI 进程（UWP/AppContainer 下候选窗与词库读写可能受限）。
