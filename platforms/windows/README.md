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
