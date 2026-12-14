# LUME- 定制修改记录（基于上游 v1.1.7）

本文档记录了对 `HloongDev/Lumedesktop`（v1.1.7，基线提交见 [`SOURCE-REVISION.txt`](SOURCE-REVISION.txt)）所做的全部裁剪、Bug 修复与功能扩展，便于后续继续定制、排障或同步上游代码。

> **定制目标**：配合 **Wallpaper Engine**、**原版 TranslucentTB** 与 **自建 Memos（`v26.x`）** 等外部工具，将桌面客户端精简为**纯本地、零后台云端请求、零冲突、低占用**的桌面增强套件（核心保留：Dock、启动台、控制中心、灵动岛、桌面组件、Memos 双向待办与 `Ctrl+F` 极速文件搜索）。

---

## 一、全部修改清单

### 1. 构建环境适配：非 C 盘 Windows SDK 自动识别
- **问题**：原生构建脚本硬编码 `C:\Program Files (x86)\Windows Kits\10`，当 Windows SDK 安装在其他盘符时，`LumeGlass.dll` 材质模块编译失败。
- **修改**：[build-material.ps1](native-rebuild/platform/windows/material/build-material.ps1#L8-L13)
  - 优先读取环境变量 `WindowsSdkDir`，其次回退查询注册表 `HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows Kits\Installed Roots\KitsRoot10`，最后回退默认 C 盘路径。

---

### 2. Dock 跨权限（UIPI）窗口唤醒增强
- **问题**：当目标应用以管理员权限（完整性级别 `0x3000`）运行时，普通权限（`0x2000`）的 `LumeShell.exe` 发送的 `SC_RESTORE` / `ShowWindow` / `SetForegroundWindow` 会被 Windows UIPI 拦截；原代码在窗口可见但被遮挡时还误返回 `true`，导致点击 Dock 图标无响应。
- **修改**：
  - [dock_sources.h](native-rebuild/platform/windows/dock/dock_sources.h) & [dock_sources.cpp](native-rebuild/platform/windows/dock/dock_sources.cpp#L348-L433)
    - 新增 `IsElevatedWindow()` / `IsElevatedProgram()`，基于 `TokenIntegrityLevel` 判断目标进程是否高于当前进程权限。
    - 在 `BringForward()` 中增加 `SwitchToThisWindow(target, TRUE)` 兜底尝试。
    - 修正返回值逻辑：对于高权限窗口，只有真正成为前台窗口才返回 `true`，不再谎报成功。
  - [dock_session.cpp](native-rebuild/apps/shell/dock_session.cpp#L1301-L1360)
    - 点击 Dock 上的 `Running` / `Window`（及 `Pinned`）项且被 UIPI 拦截激活失败时，自动通过 `OpenDesktopApplication()` 经 Shell 唤起。
    - 新增 `CanRelaunchElevated()` 排除 `cmd.exe`、`powershell.exe`、`pwsh.exe`、`wt.exe`、`conhost.exe`、`notepad.exe` 等多实例程序，避免误开新窗口。
  - [Dock.cmake](native-rebuild/cmake/Dock.cmake#L8-L9)：为 `lume-dock-runtime` 显式链接 `advapi32`。

---

### 3. 冗余与冲突模块裁剪（离线轻量化）
为了避免与已有壁纸/任务栏美化工具冲突，并去除不必要的云端请求，彻底截断以下模块的后台运行、联网请求与界面入口：

- **C++ 后端裁剪**：
  - [desktop_application.cpp](native-rebuild/apps/shell/desktop_application.cpp)
    - `ConfigureServiceLifecycle()`：不再启动 `wallpaper`、`taskbar`（消除与原版 TranslucentTB 的 `ExplorerTAP.dll` 冲突）与 `account`（零登录恢复与每分钟设备心跳）。
    - 关闭 `updateNotifications.Start()` 与 `RequestUpdate()`（禁止自动/手动联网更新检查）。
    - 将 `IslandOptions().remoteMessagesEnabled` 设为 `false`（关闭灵动岛远程消息轮询）。
    - 拦截前端壁纸/账号/更新/内置任务栏命令，并将 `applicationSettings` 的壁纸性能策略回调改为直接返回 `true`（消除 `error=performance-runtime` 误报）。
  - [self_check.cpp](native-rebuild/apps/shell/self_check.cpp#L340-L355)
    - 启动自检仅保留 `Runtime` 与 `Helpers`，不再对已裁剪的壁纸播放器、显卡视频解码和内置任务栏报异常。
- **前端管理界面精简**：
  - [state.js](native-rebuild/ui/state.js)：默认首页改为 `desktopBeauty`（打开即进入「桌面美化」主面板）。
  - [pages.js](native-rebuild/ui/pages.js)：移除顶部「首页 / 我的壁纸 / 官方壁纸」Tab，精简搜索框占位文案。
  - [catalog.js](native-rebuild/ui/catalog.js)：隐藏「任务栏美化」卡片（`hidden: true`）。
  - [titlebar.js](native-rebuild/ui/titlebar.js)：隐藏顶栏右上角登录/账号按钮。
  - [application-settings.js](native-rebuild/ui/application-settings.js)：移除设置侧栏的「性能设置（壁纸策略）」与「用户设置（账号）」，隐藏「更新提醒」、「壁纸下载目录」与「检查更新」按钮区域。
  - [app.js](native-rebuild/ui/app.js)：屏蔽 `ensureWallpaperCatalog()` 在线壁纸拉取与 `dailyUpdateReminder` 弹窗；将 `home` 导航统一重定向至 `desktopBeauty`。

---

### 4. 音乐无时间轴时自动收起空进度条（适配网易云 SMTC）
- **背景**：部分桌面播放器（如网易云音乐 PC 版）推送的 Windows SMTC 时间轴字段全为 `0`（`EndTime=0`、`Position=0`），导致音乐卡片展示空进度条和 `0:00` / `--:--`。
- **修改**：
  - [island_window.cpp](native-rebuild/platform/windows/dynamic_island/island_window.cpp)
    - **单音乐展开态**（`L1032-L1060`）及对应点击热区 `Hit()`（`L2950-L2962`）：当 `media.duration <= 0` 时隐藏时间文字和空进度条，封面与歌名微下移、播放控制按钮上移居中，点击热区同步对齐。
    - **工作区音乐卡片**（`L1916-L1943`）：同样在 `duration <= 0` 时隐藏空进度条，并将封面、文字与三枚控制按钮（含热区）紧凑居中排布。
  - [music_desktop_controls.cpp](native-rebuild/platform/windows/music_desktop_controls.cpp)
    - `Arrange(w, h, hasTimeline)`（`L81-L115`）与 `Draw()`（`L939-L975`）：无时间轴时将进度条/时间区域置空并隐藏绘制，让封面信息区与下方控制按钮垂直居中。
  - *兼容性*：若切换到支持完整 SMTC 时间轴的播放器，进度条会自动恢复显示。

---

### 5. 灵动岛移除「提醒历史」标签页
- **修改**：[dynamic_island_session.cpp](native-rebuild/apps/shell/dynamic_island_session.cpp#L360-L380)
  - `AttachHistory()` 传入空历史源，自动隐藏灵动岛顶栏的「提醒历史」图标并从滚轮/滑动切页中移除该页。
  - `RecordWhenShown()` 置空，不再写入 `reminder-history.json`；保留剪贴板、文件中转站、音乐与日历待办卡片。

---

### 6. 原生 C++ Memos（`v26.x`）双向待办同步引擎
将自建 Memos（`/api/memos` REST 接口）双向同步至共用的 `TodoSession`（一次接入，**桌面今日待办、灵动岛待办、日历待办**三处同步生效）。

- **新增文件**：
  - [todo_sync_provider.h](native-rebuild/core/todo/todo_sync_provider.h)：通用平台无关同步接口 `lume::todo::ITodoSyncProvider`（预留给未来接入其他后端）。
  - [memos_todo_sync.h](native-rebuild/platform/windows/todo/memos_todo_sync.h) & [memos_todo_sync.cpp](native-rebuild/platform/windows/todo/memos_todo_sync.cpp)：基于 Windows 原生 `WinHTTP` + `nlohmann/json` 的双向同步实现。
- **接线修改**：
  - [todo_session.h](native-rebuild/apps/shell/todo_session.h) & [todo_session.cpp](native-rebuild/apps/shell/todo_session.cpp)：新增 `DispatchFromSync()`（同步写盘不触发回写，防死循环）与 `SetLocalMutationHandler()`（用户本地操作触发异步回写），并支持跨午夜自动滚动同步日期。
  - [desktop_application.cpp](native-rebuild/apps/shell/desktop_application.cpp)：接入 `MemosTodoSync` 生命周期与 `DrainPendingWork()` UI 线程合并。
  - [LayerSessions.cmake](native-rebuild/cmake/LayerSessions.cmake#L129-L133)：将 `memos_todo_sync.cpp` 加入 `lume-calendar-session` 并链接 `winhttp`。
  - [user_data_files.h](native-rebuild/platform/windows/user_data_files.h)：注册 `memos-sync.json` 与 `memos-sync-map.json` 为受管用户数据文件。
- **核心特性**：
  - **内网直连免代理**：对局域网 / Tailscale（`100.x`）/ 环回地址自动使用 `WINHTTP_ACCESS_TYPE_NO_PROXY`，避开系统代理拦截。
  - **标签与双模式解析**：默认按 `#DDL`（含子标签、大小写不敏感）过滤；含 `- [ ]` / `- [x]` 时逐条拆分为待办，无复选框时将正文首行作为待办标题、其余行作为备注。
  - **展示层 Markdown 清理**：自动脱掉 `**粗体**`、`*斜体*`、`__下划线__`、`~~删除线~~`、`` `代码` ``、`[文本](链接)`、`### ` 标题与 `> ` 引用符号；**勾选回写 Memos 时保留原文 Markdown 格式**。
  - **双向操作映射**：
    - 勾选/取消勾选 → `GET` 最新正文后精准翻转 `[ ]` ↔ `[x]` 并 `PATCH /api/memos/{id}?updateMask=content`（无复选框 Memo 自动转为 `- [x] 原标题`）；
    - 修改标题 → `PATCH` 更新对应行；
    - 本地新建待办 → `POST /api/memos` 创建 `#DDL\n- [ ] 标题`；
    - 本地删除待办 → 单任务 Memo 安全归档（`state: ARCHIVED`），多复选框 Memo 仅移除该行。
  - **配置热加载**：修改 `Data/memos-sync.json` 保存后 10 秒内自动重载，无需重启。

---

### 7. `#DDL` 日期解析、紧迫度排序与桌面倒计时自动联动
在 Memos 同步的基础上，自动解析 `#DDL` 中的截止日期与时间，在桌面待办、灵动岛待办与桌面倒计时三端原生联动：

- **新增文件**：
  - [ddl_metadata.h](native-rebuild/core/todo/ddl_metadata.h)：纯 C++ DDL 解析、紧迫度分级、排序与最近 DDL 选取模块。
    - 解析优先级：`#due/YYYY-MM-DD` 标签（结合正文截止行补充 `HH:MM`） → 含 `截止`/`⏰`/`时间`/`DDL:`/`due:` 的行 → 通用日期（支持 `YYYY-MM-DD`、`YYYY/MM/DD`、`YYYY年M月D日`、`M月D日`、`MM-DD`）。
    - 紧迫度配色分级（仅未完成任务，已完成自动清除）：已逾期/今天 = 红、1–2 天 = 橙、3–5 天 = 黄、6 天及以上 = 蓝。
- **同步提取与备注保留**：
  - [todo_sync_provider.h](native-rebuild/core/todo/todo_sync_provider.h)、[memos_todo_sync.h](native-rebuild/platform/windows/todo/memos_todo_sync.h) & [memos_todo_sync.cpp](native-rebuild/platform/windows/todo/memos_todo_sync.cpp)
    - 单复选框 `#DDL` Memo 的剩余行（时间、地点、备注，自动剔除纯标签行 `#DDL #due/...`）整理写入任务 `notes`，并保证 `notes` 可准确还原 DDL；不污染任务 `title`（双向回写安全）。
    - 根据 `highlightDdlUrgency` 自动设置任务紧迫度颜色。
- **双端紧急度排序 + 临期胶囊标签**：
  - [today_todo_view.cpp](native-rebuild/platform/windows/today_todo/today_todo_view.cpp)：桌面「今日待办」按未完成优先、DDL 由近到远自动排序；每行右侧显示对应紧迫色的圆角胶囊（`逾期N天` / `今天 HH:MM` / `明天 HH:MM` / `后天` / `剩N天`），自动裁剪左侧标题宽度避免重叠。
  - [island_adapter.cpp](native-rebuild/apps/shell/island_adapter.cpp) & [island_window.cpp](native-rebuild/platform/windows/dynamic_island/island_window.cpp)：灵动岛待办同步按 DDL 紧急度排序，右侧时间栏直接显示紧迫度文案与对应高亮色（已完成项以淡灰简洁日期沉底）。
- **桌面「倒数日」组件自动追踪最近 DDL**：
  - [countdown_session.h](native-rebuild/apps/shell/countdown_session.h)、[countdown_session.cpp](native-rebuild/apps/shell/countdown_session.cpp) & [desktop_application.cpp](native-rebuild/apps/shell/desktop_application.cpp)
    - 新增 `CountdownSession::SetExternalOverride()`（仅运行时动态接管，不覆盖磁盘 `.event` 配置，且仅作用于主倒数日组件，不影响用户新建的其他倒数日）。
    - 优先追踪最近的今日/未来未完成 DDL（全逾期时追踪最近逾期项）；勾选完成瞬间自动切到下一个 DDL，全部完成后自动恢复原倒数日配置。

---

### 8. 残留后台监听与无用 UI/运行资源瘦身
- **拔除残留 WinEvent 全局钩子与无用状态推送**：
  - [desktop_application.cpp](native-rebuild/apps/shell/desktop_application.cpp)
    - `TaskbarConfiguration()` 固定将 `paths.allowSystemEffects` 设为 `false`，阻止 `TaskbarSession` 在构造时注册全局 `EVENT_SYSTEM_FOREGROUND`、`Explorer` 的 `EVENT_OBJECT_SHOW..LOCATIONCHANGE` 两个 `SetWinEventHook` 及 `RecoveryTimer`（消除 `taskbar-desktop` 探测与日志）。
    - `PostCurrentState()` 与 `ModuleStates()` 不再推送已裁剪模块的 `taskbar-state`、`wallpaper-state`、`account-state`、`wallpaper-engagement-state`，并移除窗口展示时的 `updateNotifications.RetryPresentation()` 调用。
- **构建与打包资产精简（不破坏源码树上游跟踪）**：
  - [LayerApps.cmake](native-rebuild/cmake/LayerApps.cmake)：取消 `LumeShell` 对 `lume-taskbar-assets`（21.2 MB `taskbar-runtime/`）的自动拷贝依赖。
  - [StageUi.cmake](native-rebuild/cmake/StageUi.cmake)：过滤未启用的内置音乐播放器目录（`music-visualizers/`、`music-effects/`、`music-material/`、`music-background/`、`music-provider-qr/`、`assets/music/`）与纯文档目录（`assets/sources/`），并在 staging 后自动清理 `release/ui/` 中不再属于清单的过期文件。

---

### 9. 桌面时钟自定义字体（设置面板 + 热加载 `Data/fonts/`）
- **数据模型与持久化**：
  - [clock_types.h](native-rebuild/core/clock/clock_types.h)、[clock_controller.cpp](native-rebuild/core/clock/clock_controller.cpp)、[json_settings_codec.cpp](native-rebuild/core/settings/json_settings_codec.cpp) & [clock_page_state.cpp](native-rebuild/core/ui/clock_page_state.cpp)
    - 为每种时钟样式的 `Appearance` 新增可选 `fontFamily`（空字符串表示「跟随样式默认」），支持向后兼容的 JSON 读写与「重置当前样式」自动还原。
- **三源 DirectWrite 字体加载与热刷新**：
  - [clock_renderer.h](native-rebuild/platform/windows/clock/clock_renderer.h)、[clock_renderer.cpp](native-rebuild/platform/windows/clock/clock_renderer.cpp)、[native_clock_window.h](native-rebuild/platform/windows/clock/native_clock_window.h)/[.cpp](native-rebuild/platform/windows/clock/native_clock_window.cpp) & [clock_runtime.h](native-rebuild/platform/windows/clock_runtime.h)
    - 支持 **自定义目录 `Data/fonts/`**（自动扫描 `.ttf`/`.otf`/`.ttc` 并通过 `ReloadCustomFonts()` 免重启热加载）、**内置 6 款艺术字体** 以及 **本机精选系统字体**，覆盖样式一至五与卡片时钟数字。
- **管理界面接入**：
  - [clock_session.h](native-rebuild/apps/shell/clock_session.h)、[desktop_application.cpp](native-rebuild/apps/shell/desktop_application.cpp)、[ui/bridge.js](native-rebuild/ui/bridge.js)、[ui/clock.js](native-rebuild/ui/clock.js)、[ui/clock.css](native-rebuild/ui/clock.css)、[ui/component-settings-commands.js](native-rebuild/ui/component-settings-commands.js) & [ui/app.js](native-rebuild/ui/app.js)
    - 在「时间」设置页新增「时钟字体」下拉选择器（含预览联动）以及「字体目录」「刷新字体」快捷按钮。

---

### 10. 全局极速文件搜索（`Ctrl+F`，图标收纳液态玻璃风 + Everything IPC / 自研 C++ 双引擎）
- **新增源码（4 个）**：
  - [file_search_engine.h](native-rebuild/platform/windows/quick_search/file_search_engine.h) & [file_search_engine.cpp](native-rebuild/platform/windows/quick_search/file_search_engine.cpp)
    - **主引擎（Everything 原生 IPC）**：零第三方 SDK 依赖，直接基于 Win32 `WM_COPYDATA`（`EVERYTHING_IPC_QUERY2`）通信（支持 Everything 1.4 / 1.5a），1–5 ms 全盘极速检索并原生支持 `ext:`、`folder:` 等 Everything 语法。
    - **备用引擎（自研 C++ 高速本地索引）**：完全不依赖微软 Windows Search；Everything 运行期间 **0 内存 / 0 CPU 占用**，仅在 Everything 未运行时按需惰性构建内存索引（`FindFirstFileExW` + `FIND_FIRST_EX_LARGE_FETCH` 优先扫描用户高频目录与固定磁盘，边建索引边出结果）。
  - [quick_search_window.h](native-rebuild/platform/windows/quick_search/quick_search_window.h) & [quick_search_window.cpp](native-rebuild/platform/windows/quick_search/quick_search_window.cpp)
    - **视觉复用图标收纳样式**：`LumeGlass.dll` 液态玻璃圆角大面板（复用 `glass_scope::Organizer`）+ 顶部双层液态玻璃搜索框胶囊（`LumeMaterialPanel`）+ 透明 `DirectWriteEdit`（支持中文 IME）+ 图标收纳同款 `2×2` 矢量徽标、放大镜、蓝白选中/悬浮底块及 `OrganizerIconCache` 异步真实文件图标。
    - **全键盘 & 鼠标交互**：支持多屏按鼠标所在屏幕智能居中弹出、`↑/↓/PageUp/PageDown` 导航、`Enter` 打开、`Ctrl+Enter` 定位所在文件夹、`Ctrl+C` 复制完整路径、`Tab` 切换筛选（`全部` / `文件夹` / `文件` / `应用`）、`Esc` 或点击外部自动隐藏、右键菜单与拖拽移动。
- **接线与热加载配置**：
  - [LayerSessions.cmake](native-rebuild/cmake/LayerSessions.cmake)、[desktop_application.cpp](native-rebuild/apps/shell/desktop_application.cpp) & [user_data_files.h](native-rebuild/platform/windows/user_data_files.h)
  - 配置文件：`Data/quick-search.json`（10 秒热加载）：支持自定义 `hotkey`（默认 `"Ctrl+F"`）、`desktopOnly`（默认 `true` 仅在桌面/桌面组件聚焦时触发，不拦截浏览器或文档的 `Ctrl+F`）、`maxResults`、`preferEverything`、`autoStartEverything`、`everythingPath` 与 `localFallbackPaths`。

---

## 二、配置文件与运行数据说明

配置文件路径：`Data/memos-sync.json`（位于运行目录 `Data/` 下）

| 字段 | 默认值 | 说明 |
|---|---|---|
| `enabled` | `false` | 总开关（按需改为 `true`） |
| `baseUrl` | `"http://localhost:5230"` | Memos 服务地址 |
| `accessToken` | `""` | Memos 设置中生成的 `memos_pat_...` 令牌（日志绝不打印） |
| `tags` | `["DDL"]` | 过滤标签列表，可自由扩展如 `["DDL", "todo"]` |
| `includeAllCheckboxes` | `false` | 设为 `true` 时额外拉取所有含复选框的 Memo（不限标签） |
| `bidirectional` | `true` | 开启/关闭双向回写 |
| `pushNewLocalTasks` | `true` | 是否将在本地新建的待办自动发布到 Memos |
| `dateMode` | `"today"` | `"today"` 全部显示在今日待办；`"parsed"` 按正文中的日期排进对应日历天 |
| `highlightDdlUrgency` | `true` | 按 DDL 临期天数自动为待办着色（红/橙/黄/蓝） |
| `syncCountdownWithNextDdl` | `true` | 自动将主「倒数日」桌面组件联动到最近一个未完成 DDL |
| `pollIntervalSeconds` | `30` | 定时拉取间隔（5–3600 秒） |
| `defaultVisibility` | `"PRIVATE"` | 新建 Memo 默认可见性（`PRIVATE` / `PROTECTED` / `PUBLIC`） |

- **本地映射表**：`Data/todo-data/local/memos-sync-map.json`（记录 `taskId <-> remoteId` 与行号，不污染任务内容）。
- **运行日志**：`Data/Diagnostics/lume.log`（搜索 `memos-sync`、`quick-search` 或 `dock` 可查同步、检索与唤醒状态）。

---

## 三、涉及文件总览

- **新增源码（8 个）**：
  - `native-rebuild/core/todo/ddl_metadata.h`
  - `native-rebuild/core/todo/todo_sync_provider.h`
  - `native-rebuild/platform/windows/todo/memos_todo_sync.h`
  - `native-rebuild/platform/windows/todo/memos_todo_sync.cpp`
  - `native-rebuild/platform/windows/quick_search/file_search_engine.h`
  - `native-rebuild/platform/windows/quick_search/file_search_engine.cpp`
  - `native-rebuild/platform/windows/quick_search/quick_search_window.h`
  - `native-rebuild/platform/windows/quick_search/quick_search_window.cpp`
- **修改源码（40 个）**：
  - C++ 后端（25 个）：`clock_session.h`、`countdown_session.h`、`countdown_session.cpp`、`desktop_application.cpp`、`dock_session.cpp`、`dynamic_island_session.cpp`、`island_adapter.cpp`、`self_check.cpp`、`todo_session.h`、`todo_session.cpp`、`clock_controller.cpp`、`clock_types.h`、`json_settings_codec.cpp`、`clock_page_state.cpp`、`clock_renderer.h`、`clock_renderer.cpp`、`clock_runtime.h`、`native_clock_window.h`、`native_clock_window.cpp`、`dock_sources.h`、`dock_sources.cpp`、`island_window.cpp`、`music_desktop_controls.cpp`、`today_todo_view.cpp`、`user_data_files.h`
  - 构建脚本（5 个）：`cmake/Dock.cmake`、`cmake/LayerApps.cmake`、`cmake/LayerSessions.cmake`、`cmake/StageUi.cmake`、`platform/windows/material/build-material.ps1`
  - 前端 UI（10 个）：`ui/app.js`、`ui/application-settings.js`、`ui/bridge.js`、`ui/catalog.js`、`ui/clock.css`、`ui/clock.js`、`ui/component-settings-commands.js`、`ui/pages.js`、`ui/state.js`、`ui/titlebar.js`

---

## 四、增量编译命令

每次修改 C++ 或 `ui/` 后（注意：因存在 `ui_integrity` SHA-256 校验，**修改 `native-rebuild/ui/` 后也必须重新构建 `LumeShell`**），先退出运行中的 `LumeShell.exe`，在已初始化 VS 2022 x64 工具链（`vcvars64.bat`）与 Ninja 的终端中运行：

```bat
chcp 65001
cd native-rebuild
cmake --build --preset windows-release --target LumeShell
```

产物位于：`build-artifacts/native-rebuild/release/LumeShell.exe`。
