# LUME- 架构导览与定制要点

> 对应源码目录：[native-rebuild/](native-rebuild/)（基于 `HloongDev/Lumedesktop` v1.1.7，C++17 / C++20 + 原生 ES 模块前端）

---

## 一、核心架构：纯原生常驻桌面层

不同于将 Dock 与桌面组件全部塞进 WebView 的方案，桌面常驻层几乎全部由**原生 C++（Win32 + Direct2D + DirectWrite + D3D11）**构建：

- **纯原生 C++ 渲染（不跑 WebView2）**：Dock、启动台（Launchpad）、控制中心（Control Center）、灵动岛（Dynamic Island）、桌面收纳盒（Organizer）、液态/毛玻璃材质（`LumeGlass.dll`）、`Ctrl+F` 极速文件搜索（`QuickSearchSession`）、最小化动画（`LumeMinimizeHook`）、径向菜单（Radial），以及时钟/日历/天气/性能/番茄钟/倒数日/时光/频谱/黄历/今日待办等桌面组件。
- **按需使用 WebView2**：仅用于**主设置/主页窗口**（`ui/index.html`）、**便签富文本编辑器**（`ui/notes.html`）等交互密集页面，生命周期由 [webview_lifecycle.cpp](native-rebuild/core/ui/webview_lifecycle.cpp) 和 [webview_process_memory.cpp](native-rebuild/platform/windows/webview_process_memory.cpp) 管控。

> [!TIP]
> **低占用优势**：平时不打开设置页或便签页时，后台可保持纯原生 C++ 常驻，几乎零 WebView2 开销。

---

## 二、总体分层与多进程架构

```mermaid
flowchart TD
    subgraph Exes["多进程运行时 (release/)"]
        Shell["LumeShell.exe (主进程: 调度全部 Session & 原生窗口)"]
        IconHost["LumeIconHost.exe (独立图标提取，防 Explorer 崩溃污染)"]
        MinHost["LumeMinimizeHost32/64 + Hook DLL (窗口最小化动效)"]
        WV2["msedgewebview2.exe (按需拉起: 设置/便签页)"]
    end

    Shell --> IconHost
    Shell --> MinHost
    Shell -.-> WV2

    subgraph Layers["CMake 4 层静态库架构 (native-rebuild/cmake/)"]
        L4["LayerApps.cmake — 可执行入口 & 资源打包"]
        L3["LayerSessions.cmake — 独立功能 Session 装配"]
        L2["LayerPlatform.cmake — Win32 / D2D / D3D11 / 硬件采集"]
        L1["LayerCore.cmake — 平台无关数据模型、协议、JSON 存储"]
        L4 --> L3 --> L2 --> L1
    end
```

### 4 层源码目录速查

| 层级 | 路径 | 职责 | 定制时什么时候改它 |
|---|---|---|---|
| **Core 层** | [native-rebuild/core/](native-rebuild/core/) | 纯 C++17 逻辑、配置结构、状态机、前后端桥接协议 | 修改默认参数、数据结构、业务规则 |
| **Platform 层** | [native-rebuild/platform/windows/](native-rebuild/platform/windows/) | Win32 窗口、D2D/DirectWrite 绘制、D3D11/WinRT 玻璃材质、Hook | 改外观、圆角、阴影、动效、交互手感、系统行为 |
| **Sessions 层** | [native-rebuild/apps/shell/](native-rebuild/apps/shell/) | 每个功能模块一个 `*_session.cpp`，由 [desktop_application.cpp](native-rebuild/apps/shell/desktop_application.cpp) 总装配 | 整块裁剪/开关某个功能模块、接入外部同步 |
| **UI 层** | [native-rebuild/ui/](native-rebuild/ui/) | 原生 ES 模块（HTML/CSS/JS，无需 Webpack/Vite 打包） | 修改设置面板、隐藏或新增设置入口 |

---

## 三、核心功能模块地图

| 模块 | 核心代码位置 | 渲染方式 | 常见定制方向 |
|---|---|---|---|
| **Dock & 启动台** | [platform/windows/dock/](native-rebuild/platform/windows/dock/) · [dock_session.cpp](native-rebuild/apps/shell/dock_session.cpp) | 原生 C++ | 调大小/间距/缩放曲线、改右键菜单、自动隐藏延迟、多屏行为 |
| **控制中心** | [platform/windows/control_center/](native-rebuild/platform/windows/control_center/) | 原生 C++ | 增删快捷开关（Wi-Fi/蓝牙/亮度/音量）、改触发入口 |
| **灵动岛** | [platform/windows/dynamic_island/](native-rebuild/platform/windows/dynamic_island/) · [dynamic_island_session.cpp](native-rebuild/apps/shell/dynamic_island_session.cpp) | 原生 C++ | 调宽高/位置、通知与日程卡片、媒体控制逻辑 |
| **极速文件搜索** | [platform/windows/quick_search/](native-rebuild/platform/windows/quick_search/) | 原生 C++ + Everything IPC | 自定义热键、索引目录过滤、结果展示样式 |
| **Memos 双向待办** | [platform/windows/todo/memos_todo_sync.cpp](native-rebuild/platform/windows/todo/memos_todo_sync.cpp) · [ddl_metadata.h](native-rebuild/core/todo/ddl_metadata.h) | WinHTTP + 原生待办/倒数日 | 适配更多 DDL 语法、修改标签过滤或同步策略 |
| **液态/毛玻璃材质** | [platform/windows/material/](native-rebuild/platform/windows/material/)（编译为 `LumeGlass.dll`） | C++20 / WinRT / D3D11 Shader | 调折射率/模糊强度/高光，或降级为 Acrylic |
| **最小化动画** | [platform/windows/minimize_animation/](native-rebuild/platform/windows/minimize_animation/) | Win32 Hook (32/64位) | 调神奇效果/缩放速度，或按需移除 Hook |
| **桌面收纳盒** | [platform/windows/organizer/](native-rebuild/platform/windows/organizer/) · `LumeIconHost.exe` | 原生 C++ | 改排版/圆角或快捷键行为 |
| **桌面小组件群** | `clock` / `calendar` / `weather` / `performance` / `pomodoro` / `countdown` / `moments` / `spectrum` / `almanac` / `today_todo` / `notes` | 除便签页外全原生 C++ | 按需开关组件、定制皮肤与字体 |
| **径向菜单** | [platform/windows/radial/](native-rebuild/platform/windows/radial/) | 原生 C++ | 自定义快捷动作或触发方式 |

---

## 四、定制开发工程要点

> [!IMPORTANT]
> 1. **改前端 `ui/` 必须重新构建 `LumeShell`（存在 SHA-256 完整性校验）**
>    [ui_integrity.cpp](native-rebuild/platform/windows/ui_integrity.cpp) 会在启动时逐文件核对 `release/ui/` 下所有文件的哈希（编译期由 `StageUi.cmake` 写入 `ui_integrity_manifest.h`）。**直接手改输出目录里的 HTML/JS 会触发校验失败**；正确做法是修改 `native-rebuild/ui/` 后执行增量编译同步生成新清单。

2. **Windows SDK 路径自适应**
   [build-material.ps1](native-rebuild/platform/windows/material/build-material.ps1#L8-L13) 已修改为优先读取 `WindowsSdkDir` 环境变量与系统注册表 `KitsRoot10`，兼容非 C 盘安装的 Windows SDK。

3. **极速增量编译**
   修改源码后，只需编译核心运行时目标（单文件改动通常仅需数秒）：
   ```bat
   chcp 65001
   cd native-rebuild
   cmake --build --preset windows-release --target LumeShell LumeLauncher LumeIconHost LumeMusicHost
   ```
   *(若只改了 Shell 或 UI，甚至只需 `--target LumeShell`)*

4. **用户配置文件完全解耦**
   所有配置按模块拆成独立 JSON（清单见 [user_data_files.h](native-rebuild/platform/windows/user_data_files.h)），如 `dock-preferences.json`、`glass-settings.json`、`dynamic-island-preferences.json`、`memos-sync.json`、`quick-search.json`。

5. **关于开源协议与品牌名**
   项目采用 **AGPL-3.0**，同时上游保留 “Lume” 商标权。公开分发修改版时请使用自定义名称与图标，并完整保留 [`LICENSE`](LICENSE)、[`THIRD-PARTY.md`](THIRD-PARTY.md) 及对应修改源码。
