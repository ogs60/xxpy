# 小熊拼音 Windows 端（TSF + 独立服务架构）

Windows 10 / 11 原生 TSF（Text Services Framework）输入法外壳，支持 64 位与 32 位桌面应用、UWP / AppContainer 沙箱应用（Edge、商店、Windows 终端等）。

## 架构说明

采用「**极简 TSF DLL（x64 + x86） + 独立后台服务与 UI 进程 `XiaoXiongServer.exe`（x64）**」分离架构：

* **`XiaoXiongPinyin.dll` / `XiaoXiongPinyin32.dll`**：极简 TSF 外壳，仅实现 `ITfTextInputProcessorEx`、`ITfKeyEventSink`、`ITfDisplayAttributeProvider`、`ITfTextLayoutSink`、`ITfLangBarItemButton` 与 `ITfCompartmentEventSink`，不链接 Rust 核心库，体积轻量。
* **`XiaoXiongServer.exe`**：单实例后台服务进程，独占链接 `xiaoxiong_core.lib`：
  * 全系统仅加载 1 份 `full.tsv` 完整词库，消除多宿主进程内存冗余；
  * 统一读写 `%APPDATA%\XiaoXiongPinyin\user.tsv`，避免多进程写冲突与 UWP 沙箱写权限受限；
  * 通过带 AppContainer 权限（`S-1-15-2-1` / Low Integrity）的 Named Pipe 为所有 64/32 位与 UWP 宿主提供按 `sessionId` 隔离的引擎服务；
  * 统一托管候选窗渲染（Per-Monitor DPI、双缓冲防闪烁、深浅色自适应、悬停高亮、滚轮翻页）。

## 构建环境要求

* Rust（`x86_64-pc-windows-msvc` 目标）
* Visual Studio 2022（含「使用 C++ 的桌面开发」与 Windows SDK）
* CMake 3.20+

## 构建与安装

```bat
cd platforms\windows
build.bat
```

构建完成后，右键以管理员身份运行 `install.bat`：

- 复制 `XiaoXiongServer.exe`、`XiaoXiongPinyin.dll`、`XiaoXiongPinyin32.dll` 与 `full.tsv` 到 `%ProgramFiles%\XiaoXiongPinyin`；
- 注册 64 位与 32 位 TSF COM 组件；
- 配置开机自启并立即启动 `XiaoXiongServer.exe`。

随后在 `设置 → 时间和语言 → 语言和区域 → 中文 → 键盘` 中添加「小熊拼音」即可使用。

卸载请右键以管理员身份运行 `uninstall.bat`（会先优雅退出 `XiaoXiongServer.exe`，保留 `%APPDATA%\XiaoXiongPinyin\user.tsv` 用户词库）。

## 常用操作与注册表配置

- **中英切换**：单击 `Shift` 或点击任务栏「中 / 英」图标
- **全拼 / 小熊双拼切换**：`Ctrl + Shift + D`，或右键点击候选窗 / 任务栏「中 / 英」图标
- **候选翻页**：`-` / `=`、`PageUp` / `PageDown`，或在候选窗上滚动鼠标滚轮

高级配置项位于 `HKCU\Software\XiaoXiongPinyin`（修改后重启 `XiaoXiongServer.exe` 生效）：

| 值名称 | 类型 | 说明 |
| --- | --- | --- |
| `ShuangpinScheme` | `REG_DWORD` | `0` = 全拼，`1` = 小熊双拼 |
| `FuzzyFlags` | `REG_DWORD` | `0x000`–`0x7FF`（`zh/z, ch/c, sh/s, an/ang, en/eng, in/ing, ian/iang, uan/uang, n/l, f/h, r/l`） |
| `PageSize` | `REG_DWORD` | `1`–`9` |
