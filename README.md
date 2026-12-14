# LUME-

基于 [HloongDev/Lumedesktop](https://github.com/HloongDev/Lumedesktop)（`v1.1.7`，源码快照见 [`SOURCE-REVISION.txt`](SOURCE-REVISION.txt)）的个人轻量离线定制版 Windows 桌面增强工具。

本项目在保留原生 C++ 渲染架构（Win32 + Direct2D + DirectWrite + D3D11 液态/毛玻璃材质）的前提下，移除了在线壁纸库、内置任务栏钩子、账号与更新遥测以及内置 Folia 在线音乐运行环境，避免与 **Wallpaper Engine**、**原版 TranslucentTB** 等已有桌面工具冲突，并新增了 **Memos 双向待办同步 + `#DDL` 紧迫度联动**、**`Ctrl+F` 极速文件搜索（Everything IPC + 自研 C++ 本地回退引擎）** 与 **桌面时钟自定义字体热加载** 等能力。

> [!NOTE]
> **合规与商标说明（AGPL-3.0 第 7 条）**：本仓库为基于上游 `HloongDev/Lumedesktop` 修改并公开源码的衍生版（**LUME-**），整体继续按 **GNU Affero General Public License v3.0（AGPL-3.0）** 开源。依据上游 README 中的 AGPL-3.0 第 7 条商标保留条款，本项目使用自定义名称 **LUME-** 进行区分，不代表官方 “Lume” 品牌或商标授权；再分发请遵守 [`LICENSE`](LICENSE) 与 [`THIRD-PARTY.md`](THIRD-PARTY.md)。

## 主要定制与新增特性

- **纯离线轻量化与零冲突裁剪**：
  - 停用内置壁纸进程（`wallpaper`）、任务栏挂钩（`taskbar` / `ExplorerTAP.dll` / `WinEventHook`）、账号心跳（`account`）、联网更新检查与灵动岛远程消息轮询。
  - 精简管理界面，默认进入「桌面美化」主面板，隐藏已裁剪模块入口；精简 `StageUi.cmake` 打包清单并移除未启用的内置音乐特效资源。
- **Memos (`v26.x` `/api/memos` REST) 双向待办同步 & `#DDL` 自动联动**：
  - 纯原生 C++ (`WinHTTP` + `nlohmann/json`) 双向同步至共享 `TodoSession`（一次同步覆盖 **桌面今日待办、灵动岛待办、日历待办**），内网/Tailscale 地址自动直连免代理。
  - 自动解析 `#DDL` / `#due/YYYY-MM-DD` / 中文日期与时间，在桌面今日待办与灵动岛显示紧迫度配色与临期胶囊标签（支持跨午夜自动滚动刷新），并可选自动联动桌面「倒数日」组件追踪最近一个未完成 DDL。
  - 配置文件：`Data/memos-sync.json`（默认 `enabled: false`，按需填入 `baseUrl` 与 `accessToken` 并启用，支持 10 秒热加载）。
- **全局极速文件搜索（`Ctrl+F`，液态玻璃风格）**：
  - 复用 `LumeGlass.dll` 液态玻璃圆角面板与 `DirectWriteEdit` 中文 IME 输入框，支持键盘导航、`Tab` 分类筛选（全部 / 文件夹 / 文件 / 应用）、`Enter` 打开、`Ctrl+Enter` 定位目录与 `Ctrl+C` 复制路径。
  - **主引擎**：原生 Win32 `WM_COPYDATA`（`EVERYTHING_IPC_QUERY2`）直连 Everything 1.4 / 1.5a，毫秒级全盘检索。
  - **备用引擎**：自研 C++ 惰性本地索引（`FindFirstFileExW` + `FIND_FIRST_EX_LARGE_FETCH`），Everything 运行时零内存/CPU 占用，未运行时按需启动。
  - 配置文件：`Data/quick-search.json`（默认 `desktopOnly: true`，仅在桌面或桌面组件聚焦时响应 `Ctrl+F`，不拦截浏览器或编辑器内的 `Ctrl+F`）。
- **桌面时钟自定义字体与热加载**：
  - 在「时间」设置页新增字体选择器，支持将 `.ttf` / `.otf` / `.ttc` 放入 `Data/fonts/` 后免重启热刷新，覆盖样式一至五与卡片时钟数字。
- **Dock 与媒体卡片细节优化**：
  - 修复普通权限主程序无法从 Dock 唤醒管理员权限（UIPI 隔离）窗口的问题。
  - 适配无时间轴的 Windows SMTC 媒体会话（如网易云音乐 PC 版），自动收起空进度条并居中排布控件。
  - 移除灵动岛「提醒历史」标签页，保持界面简洁。
- **构建环境自适应**：
  - 修复 `build-material.ps1` 硬编码 C 盘 Windows SDK 路径的问题，自动从 `WindowsSdkDir` 环境变量或注册表定位 Windows Kits 10。

完整修改细节与代码索引见 [`CUSTOMIZATIONS.md`](CUSTOMIZATIONS.md)，模块架构说明见 [`lume_architecture_guide.md`](lume_architecture_guide.md)。

## 快速配置（可选功能）

### 1. Memos 双向待办同步（`Data/memos-sync.json`）

首次启动会自动生成模板文件 `Data/memos-sync.json`（默认关闭）。如需开启，将其修改为：

```json
{
  "version": 1,
  "enabled": true,
  "baseUrl": "http://localhost:5230",
  "accessToken": "your_memos_access_token",
  "tags": ["DDL"],
  "includeAllCheckboxes": false,
  "bidirectional": true,
  "pushNewLocalTasks": true,
  "dateMode": "today",
  "highlightDdlUrgency": true,
  "syncCountdownWithNextDdl": true,
  "pollIntervalSeconds": 30,
  "defaultVisibility": "PRIVATE"
}
```

### 2. 极速文件搜索（`Data/quick-search.json`）

首次启动会自动生成 `Data/quick-search.json`，保存后 10 秒内自动热加载：

- `hotkey`：默认 `"Ctrl+F"`，支持 `Ctrl` / `Alt` / `Shift` / `Win` 组合键。
- `desktopOnly`：默认 `true`（仅桌面 / 任务栏 / 桌面组件聚焦时生效）；设为 `false` 可全局呼出。
- `everythingPath`：若未安装在默认路径或 `PATH` 中，可手动填写 `Everything.exe` 路径。
- `localFallbackPaths`：可选追加本地备用索引扫描目录。

### 3. 时钟自定义字体（`Data/fonts/`）

将 `.ttf` / `.otf` / `.ttc` 字体文件放入运行目录下的 `Data/fonts/`，在设置页「时间 → 时钟字体」点击刷新即可热加载使用。

## 目录结构

| 入口 | 内容 |
|---|---|
| [`native-rebuild/`](native-rebuild/) | 客户端源码、资源、测试与构建脚本 |
| [`CUSTOMIZATIONS.md`](CUSTOMIZATIONS.md) | 相对上游 v1.1.7 的全部定制修改清单 |
| [`lume_architecture_guide.md`](lume_architecture_guide.md) | 4 层源码架构与模块导览 |
| [`BUILDING.md`](BUILDING.md) | 编译、测试和安装包生成方法 |
| [`CHANGELOG.md`](CHANGELOG.md) | 更新记录（含上游 v1.1.7 与本定制版变更） |
| [`THIRD-PARTY.md`](THIRD-PARTY.md) | 第三方组件与许可 |
| [`SOURCE-REVISION.txt`](SOURCE-REVISION.txt) | 上游基线版本与源码提交记录 |

## 构建

详见 [`BUILDING.md`](BUILDING.md)。在已配置好 MSVC x64 环境（`vcvars64.bat`）与 Ninja 的终端中：

```bat
chcp 65001
cd native-rebuild
cmake --preset windows-release
cmake --build --preset windows-release --target LumeShell LumeLauncher LumeIconHost LumeMusicHost
```

> 修改 `native-rebuild/ui/` 中的前端文件后也请重新构建 `LumeShell`，以便同步更新编译期生成的 `ui_integrity` SHA-256 校验清单。

## 许可与致谢

- 上游项目：[HloongDev/Lumedesktop](https://github.com/HloongDev/Lumedesktop)（Copyright (C) 2026 Lume 作者）
- 本衍生项目 **LUME-** 按 **GNU Affero General Public License v3.0（AGPL-3.0）** 发布，许可全文见 [`LICENSE`](LICENSE)。
- 第三方开源组件、字体与资源许可见 [`THIRD-PARTY.md`](THIRD-PARTY.md)。
- **免责声明**：本仓库源代码仅供学习、研究与技术交流使用，按“现状”提供，不提供任何明示或默示担保（见 `LICENSE` 第 15、16 条）。若权利人认为仓库内容侵犯合法权益，请通过 GitHub Issues 联系。
