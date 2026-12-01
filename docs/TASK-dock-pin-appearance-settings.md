# 任务书：Dock 任意固定 · 菜单栏与 Dock 外观自定义（材质 / 颜色 / 透明度 / 尺寸自由组合）· 设置界面整体重设计

> 仓库：`C:\Users\15706\Desktop\macOS`（AquaShell 原生主线，Zig 0.15.2 构建 + C/C++）
> 基线：`main` @ `0b5f08c`（feat(m7): integrate Windows Jump Lists into Dock menus）**加上工作区里尚未提交的 M4 角标改动**（`attention.c`、`dock_view.c`、`tray_host.c` 等 16 个文件，以及被删除的 `PRD.md`）。开工第一步见 §10.1。
> 上位文档：`PRD-native.md`（§0.1 已定决策、§0.2 硬规则、§14 已知陷阱）。**与 PRD 硬规则冲突时以 PRD 为准**。PRD 已定的材质规则继续有效：优先 DWM Acrylic/Mica，失败回退半透明实色，文字对比度 ≥ 4.5:1。
> 姊妹文档：`docs/TASK-tray-dock-notifications.md`（托盘、角标、跳转列表，M1–M7 已基本完成）。本任务书的里程碑编号用 **A1–A6**，避免和它混淆。
> 文中 `文件:行号` 指向当前工作区代码，可能有几行偏差，以函数名为准。
> 本文写于 2026-12-01，只做设计，不含实现。

---

## 目录

0. 一页摘要
1. 现状与问题（含代码定位）
2. 目标 / 非目标
3. 功能 P：Dock 任意快捷方式固定
4. 功能 L：菜单栏与 Dock 外观自定义（材质系统）
5. 功能 S：设置界面整体重设计
6. 配置文件 schema 汇总
7. 里程碑
8. 风险清单
9. 测试计划
10. 给实施 agent 的硬约束
11. 可直接粘贴的开工提示词

---

## 0. 一页摘要

| 需求 | 现状 | 方案 |
| --- | --- | --- |
| **拖动任意快捷方式都能固定到 Dock** | 只接受资源管理器给出的**文件路径**（`CF_HDROP`），而且只认 `.exe/.lnk/.url/.appref-ms` 四种扩展名。文件夹、文档、`.bat`、开始菜单里的商店应用、浏览器地址栏的网址、“此电脑 / 控制面板”这类虚拟项目都拖不进来；Dock 自动隐藏时拖到屏幕底部也不会弹出 | 重写拖放目标：同时接受文件路径、**Shell 项目列表**（`CFSTR_SHELLIDLIST`，覆盖开始菜单和商店应用）、**网址**（`CFSTR_INETURLW`）。任何能解析出来的东西都能固定：应用进左侧应用区，文件 / 文件夹 / 网址进右侧“文件区”（macOS 布局）。拖入时图标让位、显示系统拖动图像、Dock 自动弹出；重复固定时让已有图标跳一下而不是静默失败 |
| **菜单栏和 Dock 外观自由组合**：亚克力、液态玻璃等材质 × 透明度 × 颜色 × 大小 | 菜单栏写死为“整窗 Acrylic + 固定色调”；Dock 底板只是**一块半透明圆角矩形，背后没有任何模糊**；尺寸只有 36/48/64 三档 | 新增统一的“表面样式”（`AsSurfaceStyle`），菜单栏和 Dock 各一份，可联动。6 种材质：纯色、半透明、毛玻璃、亚克力、**液态玻璃**、全透明；每种都能叠加颜色、不透明度、圆角、描边、阴影、高光、噪点；尺寸改为连续滑块。内置 6 个预设，可另存、导入导出。Dock 的真模糊用一个跟随底板的**背板窗口**实现（详见 4.4） |
| **设置界面太老土** | 自绘 D2D 界面：灰色侧栏 + 白卡片 + 文字按钮（“上移 / 下移 / 移除”），固定应用全显示同一个占位图标，没有滑块、取色、预览 | 按 macOS 系统设置（Sonoma / Tahoe）的视觉语言重做：Mica 窗口背景、带彩色方块图标的侧栏、侧栏搜索、新增“外观”页（带**实时预览**小桌面）、真实应用图标列表 + 拖动排序 + 悬停“−”、连续滑块、色板 + 取色器、材质卡片选择、平滑动画。拖滑块时菜单栏和 Dock **实时变化**，松手才写盘 |

**关键可行性结论（必须先读）**

1. **Dock 背后的真模糊**：现在 Dock 是一个横跨屏幕的透明大窗口，窗口级 Acrylic 只能作用于整个窗口矩形，所以底板没法单独模糊。方案 A（必须交付）：在 Dock 窗口正下方放一个和底板一样大的“背板窗口”，只给它开 Acrylic / 毛玻璃，用窗口区域裁成圆角，再由 Dock 窗口在上面画抗锯齿描边盖住区域边缘的锯齿。方案 B（可选升级）：手写 `Windows.UI.Composition` 的 ABI 接口，用 `HostBackdropBrush` + 圆角几何裁剪，得到抗锯齿圆角和可调模糊强度。工具链里**没有** `windows.ui.composition.h`（已确认），所以 B 需要一个 0.5 天的验证（spike），不通过就只交付 A。
2. **“液态玻璃”**：macOS 26 的液态玻璃是**实时折射背后内容**。在 Windows 上要真折射，得持续截取桌面像素再跑着色器，内存和 GPU 开销违背“几十 MB 内存”目标。v1 做**视觉近似**：低色调的模糊底 + 边缘镜面高光 + 内发光 + 底部内阴影 + 边缘“厚度带” + 跟随鼠标移动的高光点。真折射列为非目标（§2.2）。
3. **模糊强度**：方案 A 下系统只提供两档固定强度（毛玻璃更轻、亚克力更重），所以“模糊强度”滑块**只在方案 B 成功时出现**；方案 A 下用“毛玻璃 / 亚克力”两种材质来区分。
4. **Windows 关闭了“透明效果”、开了高对比度、或省电模式**时，所有材质自动退回纯色，设置页显示原因。这是系统要求，不是 bug。

---

## 1. 现状与问题（含代码定位）

### 1.1 Dock 固定

- 拖放目标：`src/ui/dock_drop.c`
  - `data_object_has_droppable_files` `:25` 只读 `CF_HDROP`；`as_dock_drop_is_droppable_path` `:10` 转调 `as_apps_pin_file_kind`（`src/apps/window_scan.c:695`），只认 `.exe/.lnk/.url/.appref-ms`。
  - `drop_drag_enter / drop_drag_over` `:80 / :97` 固定返回 `DROPEFFECT_LINK`，没有看来源允许哪些效果。有些来源不提供 LINK，指针会显示“禁止”。
  - 没有使用 `IDropTargetHelper`，拖动时看不到系统的拖动图像。
- 落点处理：`on_dock_drag_over` `shell_host.c:732`、`on_dock_files_dropped` `shell_host.c:746`；插入位置提示是一根 3 px 竖线 `g_pin_drop_visual`（`dock_view.c:666`）。
- 启动台拖到 Dock：`shell_host.c:822-862`（M5 已完成，有发送方进程校验，**可作为 IPC 模板**）。
- 固定项生成：`as_apps_build_pin_from_file`（`window_scan.c:707`），`.lnk` 不解析目标，直接把 `.lnk` 当目标。所以同一个应用经桌面快捷方式和开始菜单快捷方式固定两次，会变成两个图标。
- Dock 自动隐藏时窗口区域只剩底部 3 px 热区（`sync_input_region` `dock_view.c:366`）。OLE 拖动经过热区时 `on_dock_drag_over` 先判断 `as_dock_view_nchit`，**不在图标上就直接返回**，所以拖到屏幕底部 Dock 不会弹出。
- 设置页“添加应用…”：`sp_pick_app_files`（`settings_panel.c:707`）只筛 `.exe/.lnk`；失败提示写死“不是 .exe / .lnk”（`:905`）。

### 1.2 外观

- 渲染：`src/render/render_backend.cpp`
  - `as_window_set_acrylic` `:770`：`SetWindowCompositionAttribute` + `ACCENT_ENABLE_ACRYLICBLURBEHIND(4)`，只有“开 / 关”和一个色调参数。
  - 只能画纯色填充的圆角矩形（`as_visual_render_round_rect_in_canvas`），**没有渐变、内阴影、噪点、外阴影**。
- 菜单栏：`src/ui/menubar_view.c`
  - 色调写死：`acrylic_tint_for_theme` `:99`（深色 `29,29,31,186`，浅色 `245,245,247,198`），失败回退 `fallback_bg_for_theme` `:95`。
  - 应用位置：`as_menubar_layout` `:899`，只在深浅色切换时设一次；背景层 `:742`。文字颜色只看深浅色（`text_color_for_theme`）。
- Dock：`src/ui/dock_view.c`
  - 底板 `:507-516`：`tray_fill` 深色 `30,30,30,192` / 浅色 `245,245,247,199`，圆角 `px(20)`，**背后没有模糊**。
  - 尺寸来自 `dock.icon_size`（36/48/64 三档，设置页 `settings_panel.c:917`）。
- 配置：`AsDockConfig` / `AsMenuBarConfig`（`src/core/config.h:77 / :117`）里没有任何外观字段。

### 1.3 设置界面（截图对照）

- `src/panels/settings_panel.c`，**独立进程**（`--panel-settings`，`panel_launcher.c:152`）。改动写入 `config.json`，主进程轮询 `as_config_store_reload_if_changed`（`shell_host.c:2431`）后生效，**有延迟，不能做实时预览**。
- 即时模式 D2D 自绘：调色板 `sp_build_palette` `:97`；控件只有开关 `ui_toggle`、分段 `ui_segmented`、步进器 `ui_stepper`、文字按钮行 `ui_buttons`、列表行 `ui_list_row` `:482`、侧栏 `ui_sidebar` `:1251`。
- 截图里的问题：
  1. 每个固定应用都显示同一个占位字形 `0xE8FC`（`:974`），不是应用自己的图标。
  2. “上移 / 下移 / 移除”是三个蓝 / 红文字按钮，像网页后台。
  3. 说明文字过时（代码已支持 `.url/.appref-ms`，文字还写 `.exe 或 .lnk`），并且用“红色”表示失效，缺少图标提示。
  4. 底部“添加应用… / 恢复默认”是灰色方块按钮，层级不清。
  5. 整体：侧栏是纯灰实色、字形图标单色、没有窗口材质、没有动画、没有滑块和取色、没有预览，信息密度和 macOS 系统设置差距大。

---

## 2. 目标 / 非目标

### 2.1 目标

1. 从桌面、资源管理器、开始菜单（固定区和“所有应用”）、启动台、浏览器地址栏、第三方文件管理器拖进来的**任何快捷方式、程序、文件、文件夹、网址**，都能固定到 Dock，并且持久化；拖动过程有清晰的让位动画和拖动图像。
2. 菜单栏和 Dock 的外观可以独立设置或联动：材质（6 种）、颜色、不透明度、圆角、描边、阴影、高光、噪点、尺寸，**任意组合**，拖滑块即时生效。
3. 提供内置预设和用户自定义预设，支持导入 / 导出。
4. 设置界面整体重做成现代 macOS 风格，所有现有设置项保留、不丢功能。
5. 空闲内存增量 ≤ 3 MB，空闲时 CPU 0%（材质是静态的，不能每帧重画）。

### 2.2 非目标

- **不做真正的实时折射**（逐帧截取桌面再做位移着色器）。原因：内存和 GPU 开销与“几十 MB”目标冲突。“液态玻璃”是视觉近似，以后如需真折射另立任务评估。
- 不做 Dock 位置左 / 右（`dock.position` 字段保留但本任务不实现竖向 Dock）。
- 不做文件夹“堆栈”弹出（PRD A8 已排除）：固定的文件夹点击就是在资源管理器里打开。
- 不改启动台、聚焦搜索、控制中心的材质（可在 A6 后另立任务，复用本任务的材质系统）。
- 不注入、不 hook 任何进程；不要求管理员（PRD §0.2）。
- 不替用户移动或复制文件：拖放永远不返回 `DROPEFFECT_MOVE`。

---

## 3. 功能 P：Dock 任意快捷方式固定

### 3.1 用户故事

- 我从桌面把任意快捷方式（包括指向文件夹、文档、批处理、带参数的程序）拖到 Dock，它就固定在我松手的位置。
- 我从开始菜单的“所有应用”里把“计算器”“微信”拖到 Dock，也能固定。
- 我从浏览器地址栏把网址拖到 Dock，Dock 右侧出现这个网站的图标，点它用默认浏览器打开。
- Dock 自动隐藏时，我拖着东西碰到屏幕底部，Dock 自动滑出来让我放。
- 同一个应用我不小心又拖了一次，Dock 让原来的图标跳一下告诉我“已经在了”，不会多出一个。

### 3.2 能接受的拖放数据（按优先级读取）

| 数据格式 | 典型来源 | 处理 |
| --- | --- | --- |
| `CFSTR_SHELLIDLIST`（Shell 项目列表） | 开始菜单、`shell:AppsFolder`、资源管理器（含“此电脑”“控制面板”“回收站”等虚拟项目） | 用 `SHCreateShellItemArrayFromDataObject` 得到 `IShellItemArray`，逐项按 3.3 分类。**首选**，因为它覆盖没有文件路径的项目 |
| `CF_HDROP`（文件路径） | 资源管理器、桌面、Everything、Total Commander 等 | 没有 Shell 项目列表时使用；每个路径用 `SHCreateItemFromParsingName` 转成 `IShellItem` 后走同一条流程 |
| `CFSTR_INETURLW` / `UniformResourceLocatorW` | 浏览器地址栏、网页链接 | 生成“网址”固定项；名称取 `CFSTR_FILEDESCRIPTORW` 里的标题（浏览器通常会提供 `xxx.url` 文件名），没有就用域名 |
| 启动台内部拖动 | 启动台（主进程内） | 保持现有通道（`shell_host.c:822`），不改 |

- 一次拖入多项：最多 16 项，按原顺序从落点依次插入（现有逻辑）。
- 拖放效果：看 `DragEnter / DragOver` 给的 `*pdwEffect`（来源允许的效果），按 **LINK → COPY** 选第一个可用的；两个都不可用返回 `NONE`。**永远不返回 MOVE**，否则资源管理器会把用户文件删掉。
- 接入 `IDropTargetHelper`（`CLSID_DragDropHelper`），在 `DragEnter / DragOver / DragLeave / Drop` 里转调，让系统的拖动图像（半透明图标 + “链接到 Dock”文字）跟随指针。描述文字用 `DROPDESCRIPTION`：`DROPIMAGE_LINK`，文字“固定到 Dock”；重复项改为“已在 Dock 中”。

### 3.3 分类与固定项生成

新增纯逻辑模块 `src/apps/pin_resolve.c/.h`（分类规则做成纯函数便于单测，Shell 调用部分放在 `pin_resolve_shell.c`）。

```c
typedef enum {
    AS_PIN_CLASS_APP = 0,      /* 程序、商店应用、指向程序的快捷方式 */
    AS_PIN_CLASS_DOCUMENT,     /* 普通文件、指向文件的快捷方式 */
    AS_PIN_CLASS_FOLDER,       /* 文件夹、库、指向文件夹的快捷方式、"此电脑"等虚拟文件夹 */
    AS_PIN_CLASS_URL,          /* .url / .website / 网址 */
    AS_PIN_CLASS_UNSUPPORTED
} AsPinClass;

typedef struct {
    AsPinClass cls;
    AsPinnedApp pin;           /* 复用现有结构，新增字段见 6 */
    wchar_t identity[AS_PATH_CAP + 8];  /* 去重键：aumid:xxx / exe:<小写路径> / file:<小写路径> / url:<规范化网址> / pidl:<解析名> */
} AsPinCandidate;

BOOL as_pin_resolve_item(IShellItem *item, AsPinCandidate *out);   /* Shell 部分 */
BOOL as_pin_resolve_url(const wchar_t *url, const wchar_t *title, AsPinCandidate *out);
int  as_pin_find_duplicate(const AsConfig *cfg, const AsPinCandidate *c); /* 纯函数 */
```

分类规则（按顺序）：

1. 项目带 `PKEY_AppUserModel_ID`，或解析名以 `shell:AppsFolder\` 开头 → **应用**，`kind="aumid"`，`target="shell:AppsFolder\<AUMID>"`。
2. `.lnk`：用 `IShellLinkW` **解析但不改写**：
   - 快捷方式里有 AUMID → 应用，`identity=aumid:…`，`target` 仍是 `.lnk`（保留参数、工作目录、“以管理员身份运行”标记）。
   - 目标是可执行文件（`.exe/.com/.bat/.cmd/.ps1/.msc/.cpl`）→ 应用，`identity=exe:<目标小写路径>`，`target` 仍是 `.lnk`。用目标 exe 路径和运行中窗口匹配（现有 `pin_aumid / resolved_aumid` 逻辑），这样桌面和开始菜单两个快捷方式固定的是同一个应用。
   - 目标是文件夹 → 文件夹；目标是其他文件 → 文档。
   - 目标解析失败（指向已删除的东西、网络路径不在线）→ 仍然固定，按应用处理，图标取快捷方式自己的图标，名称取快捷方式文件名；设置页标记“目标不可用”。
3. `.exe/.com/.bat/.cmd/.ps1/.msc/.cpl/.appref-ms` → 应用。
4. `.url/.website` → 网址（读 `InternetShortcut` 的 `URL=` 和图标）。
5. 文件夹或 `SFGAO_FOLDER` 的虚拟项目（此电脑、控制面板、回收站、网络位置）→ 文件夹，`kind="shellitem"`，`target` 存 `SHGetNameFromIDList(SIGDN_DESKTOPABSOLUTEPARSING)` 得到的解析名（如 `::{20D04FE0-…}`），启动时用 `SHParseDisplayName` 还原再 `ShellExecuteEx(SEE_MASK_IDLIST)`。
6. 其他任何文件 → 文档。
7. 都不满足 → 不支持，拖动时显示禁止指针。

**名称**：优先 `SIGDN_NORMALDISPLAY`（会给出本地化名称，如“计算器”“此电脑”），`.lnk` 用快捷方式文件名（去扩展名）。

**图标**：统一用 `IShellItemImageFactory::GetImage`（`SIIGBF_ICONONLY`，物理像素 = 图标尺寸 × 最大放大倍数 × DPI），写入现有 `icon_cache`。网址图标：`.url` 自带图标就用它，否则用默认浏览器图标叠一个小地球角标（不联网下载网站图标）。

**去重**：`as_pin_find_duplicate` 按 `identity` 比较。重复时不插入，对已有图标调用 `as_dock_view_start_bounce`，拖动描述文字显示“已在 Dock 中”。

### 3.4 Dock 布局：应用区与文件区

- 采用 macOS 布局：`应用固定项 | 运行中未固定应用 | 分隔线 | 文件区（文档 / 文件夹 / 网址）| 回收站`。
- `AsPinnedApp` 加字段 `zone`：`"apps"`（默认，兼容旧配置）或 `"files"`。分类为应用的进应用区，其他进文件区。
- 拖入时插入位置只在对应区域内计算：把文档拖到应用区中间，提示线自动出现在文件区最近的位置（并在 Dock 上方显示提示 pill“文档会放在右侧”）。
- 文件区项目没有运行点，右键菜单为：打开、在资源管理器中显示、从 Dock 中移除。网址项右键：打开、复制网址、从 Dock 中移除。
- 拖动排序和拖出移除（`dock_view.c` 现有逻辑）对文件区同样生效，但**不能跨区**拖动。
- 上限：两区合计仍是 `AS_MAX_PINNED_APPS = 48`；满了显示提示 pill“Dock 已满（48 个）”。

### 3.5 拖入时的视觉与交互

- **让位动画**替换现在的 3 px 提示线：指针所在插入点两侧图标以 160 ms 缓动分开，空出一个图标宽度的位置（与 Dock 内部拖动排序同一套动画曲线）。拖离 Dock 后 160 ms 合拢。
- 拖动经过时，Dock 按当前放大设置照常放大（让用户看清落点）。
- **自动隐藏**：拖动进入底部热区（窗口区域那 3 px）时立即 `as_dock_view_reveal()` 并取消自动隐藏计时；整个拖动期间保持显示；拖动离开 Dock 区域 600 ms 后再按自动隐藏规则收起。修 `on_dock_drag_over` `shell_host.c:732`：热区命中也算“在 Dock 上”。
- **拖到已有应用图标上**（图标中心 60% 区域停留 300 ms）：图标高亮，松手 = **用这个应用打开拖入的文件**（macOS 行为），不固定。应用区图标才支持；商店应用用 `IApplicationActivationManager::ActivateForFile`，其他用 `ShellExecuteEx`，把 exe 当程序、文件当参数（带引号）。拖动描述文字改为“用 微信 打开”。
- 全屏应用时 Dock 不接受拖放（现有逻辑）。

### 3.6 其他添加入口

- 设置 → Dock → 已固定的应用 → “+” 按钮弹出菜单：
  - **从已安装应用中选择…**：一个带搜索框和真实图标的应用选择表（数据来自 `app_catalog`，包括商店应用），可多选。商店应用从此不必拖。
  - **选择文件或文件夹…**：系统 `IFileOpenDialog`，允许任意文件（`FOS_ALLNONSTORAGEITEMS` + `FOS_FORCEFILESYSTEM` 关闭），可多选。文件夹另起一次 `FOS_PICKFOLDERS`。
  - **添加网址…**：一个两栏小表单（名称、网址）。
- 设置页列表本身也是拖放目标：把东西拖进列表，效果和拖到 Dock 一样。
- 拖到 Dock 的右键菜单、启动台“添加到 Dock”保持不变。

### 3.7 验收标准

| ID | 标准 |
| --- | --- |
| P-AC1 | 从桌面分别拖入：指向 exe 的快捷方式、指向文件夹的快捷方式、指向 `.docx` 的快捷方式、`.bat`、`.ps1`、文件夹本身、`.pdf`，全部固定成功，分别进入正确的区域，点击能打开 |
| P-AC2 | 从开始菜单“所有应用”拖入“计算器”（商店应用）和“微信”（普通应用），都能固定；打开后运行点亮在**同一个**图标上 |
| P-AC3 | 从 Edge / Chrome 地址栏拖入网址，Dock 文件区出现网址项，点击用默认浏览器打开；名称为网页标题或域名 |
| P-AC4 | 从资源管理器拖入“此电脑”和“控制面板”，能固定并打开 |
| P-AC5 | 桌面快捷方式和开始菜单快捷方式先后拖入同一个应用：只保留一个图标，第二次时原图标跳一下，提示“已在 Dock 中” |
| P-AC6 | 拖动时能看到系统拖动图像和“固定到 Dock”文字；插入点两侧图标平滑分开；拖走后合拢 |
| P-AC7 | Dock 自动隐藏时，拖着文件碰到屏幕底部 ≤ 150 ms Dock 滑出，可以放下；放下或离开后按规则收起 |
| P-AC8 | 把 `.txt` 拖到“记事本”图标上停留，图标高亮，松手用记事本打开该文件，Dock 没有新增项 |
| P-AC9 | 资源管理器只允许 COPY 的来源（例如压缩包内部）拖入时指针不是“禁止”；**任何情况下源文件都不会被移动或删除**（拖入后检查源文件仍在原位） |
| P-AC10 | 设置页“+ → 从已安装应用中选择…”能搜索、显示真实图标、多选固定商店应用 |
| P-AC11 | 指向已删除程序的快捷方式也能固定，设置页显示“目标不可用”并有警告图标 |
| P-AC12 | 不回归：Dock 内拖动排序、向上拖出移除、启动台拖到 Dock、右键“保留在 Dock 中”、点击穿透（`sync_input_region`） |

---

## 4. 功能 L：菜单栏与 Dock 外观自定义（材质系统）

### 4.1 用户故事

- 我想让 Dock 像 macOS 26 那样是透亮的液态玻璃，菜单栏则完全透明只剩文字。
- 我想把 Dock 调成带一点蓝色的亚克力，不透明度 40%，圆角大一点，图标 56 px。
- 我调的时候，拖动滑块，桌面上的 Dock 和菜单栏马上跟着变，不用点“应用”。
- 我调好一套想保存下来，过几天换回来；也想把这套发给朋友。

### 4.2 材质定义（决定版）

| 材质 ID | 显示名 | 背后模糊 | 实现（方案 A） | 可调参数 |
| --- | --- | --- | --- | --- |
| `solid` | 纯色 | 无 | 只画 DComp 填充层，窗口不开 accent | 颜色、不透明度（默认 100%）、描边、阴影、圆角 |
| `translucent` | 半透明 | 无 | 同上，不透明度默认 70% | 同上 |
| `blur` | 毛玻璃 | 轻 | `ACCENT_ENABLE_BLURBEHIND (3)`，再叠一层色调 | 颜色、不透明度、描边、阴影、圆角 |
| `acrylic` | 亚克力 | 重 | `ACCENT_ENABLE_ACRYLICBLURBEHIND (4)`（现状），色调交给 accent 的 `GradientColor`；叠 Fluent 风格噪点纹理 | 以上 + 噪点 |
| `liquidGlass` | 液态玻璃 | 轻 | `blur` 底 + 低色调（默认不透明度 18%）+ 4.6 节的高光层组 | 以上 + 高光强度、边缘厚度、跟随鼠标高光 |
| `clear` | 全透明 | 无 | 不画底板；菜单栏文字和 Dock 运行点加 1 px 柔和阴影保证可读 | 文字颜色、阴影 |

- **颜色**：`auto`（跟随深浅色，等于现在的默认色）/ `accent`（系统强调色，读 `DwmGetColorizationColor` 或 `UISettings`，变化时更新）/ `custom`（`#RRGGBB`）。
- **不透明度**：0–100%，是色调层的 alpha。纯色材质下 < 100% 就等同半透明，不另做限制。
- **文字 / 前景色**（菜单栏文字、Logo、托盘区高亮、Dock 运行点和角标描边）：`auto` / `light` / `dark`。`auto` 的规则见 4.7。
- **尺寸**（不属于材质，但在同一页设置）：
  - Dock 图标尺寸：滑块 32–96 px，步进 2，默认 48（旧的 36/48/64 原样兼容）。
  - Dock 放大倍数：滑块 1.0–2.5×（现有步进器替换为滑块）。
  - Dock 底板内边距：紧凑 / 标准 / 宽松（6 / 10 / 14 dp）。
  - 菜单栏高度：滑块 24–40 dp，默认保持现值；文字大小随高度在 12–15 px 自动取。
  - 菜单栏形态：`attached`（贴顶，现状）/ `floating`（悬浮：左右上各留 8 dp，圆角可调；工作区仍按菜单栏底边计算）。悬浮形态为 **P2**，A3 完成后再做。
- **圆角**：Dock 0–32 dp（默认 20，现值）；菜单栏只在悬浮形态下可调。
- **描边**：开 / 关 + 不透明度 0–100%（默认开，现有 1 px 发丝线）。
- **阴影**（Dock，悬浮菜单栏）：0–100%，默认 30%。用缓存的 D2D 阴影位图，只在尺寸变化时重画。

### 4.3 数据模型

```c
typedef enum { AS_MAT_SOLID = 0, AS_MAT_TRANSLUCENT, AS_MAT_BLUR, AS_MAT_ACRYLIC, AS_MAT_LIQUID_GLASS, AS_MAT_CLEAR } AsMaterial;
typedef enum { AS_TINT_AUTO = 0, AS_TINT_ACCENT, AS_TINT_CUSTOM } AsTintMode;
typedef enum { AS_FG_AUTO = 0, AS_FG_LIGHT, AS_FG_DARK } AsForegroundMode;

typedef struct {
    AsMaterial material;
    AsTintMode tint_mode;
    AsColor tint_custom;        /* a 忽略，用 opacity */
    int opacity;                /* 0..100 */
    AsForegroundMode foreground;
    int corner_radius;          /* dp */
    BOOL border;
    int border_opacity;         /* 0..100 */
    int shadow;                 /* 0..100 */
    int highlight;              /* 0..100，仅液态玻璃 */
    int edge_thickness;         /* 0..100，仅液态玻璃 */
    BOOL cursor_highlight;      /* 仅液态玻璃 */
    int noise;                  /* 0..100，仅亚克力 */
    int blur_strength;          /* 0..100，仅方案 B 可用；方案 A 忽略 */
} AsSurfaceStyle;

/* 纯函数：把用户设置 + 当前环境解析成渲染要用的具体值 */
typedef struct {
    BOOL dark_theme, transparency_enabled, high_contrast, battery_saver;
    AsColor system_accent;
    float backdrop_luma;        /* 0..1，估计的背后亮度，见 4.7；未知 = -1 */
} AsSurfaceEnv;

typedef struct {
    AsMaterial effective;       /* 回退后的材质 */
    int accent_state;           /* 0/3/4 给 SetWindowCompositionAttribute */
    AsColor accent_gradient;    /* accent 的 GradientColor */
    AsColor fill;               /* DComp 色调层 */
    AsColor border, text, text_shadow;
    float corner_px, shadow_alpha, highlight, edge, noise;
    const wchar_t *fallback_reason;  /* NULL 或 “已关闭透明效果” 等，设置页显示 */
} AsSurfaceResolved;

void as_surface_style_defaults(AsSurfaceStyle *s, BOOL for_dock);
void as_surface_style_normalize(AsSurfaceStyle *s);
void as_surface_resolve(const AsSurfaceStyle *s, const AsSurfaceEnv *env, UINT dpi, AsSurfaceResolved *out);
float as_color_contrast_ratio(AsColor a, AsColor b);   /* WCAG */
```

放在新文件 `src/ui/surface_style.c/.h`，纯逻辑，加入 `tests/m0_tests.zig`。

**回退规则**（`as_surface_resolve` 里实现，全部有单测）：

| 条件 | 结果 |
| --- | --- |
| 系统“透明效果”关闭（`HKCU\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize\EnableTransparency = 0`） | 所有材质 → `solid`，不透明度 100%；原因“Windows 已关闭透明效果” |
| 高对比度（`SystemParametersInfo(SPI_GETHIGHCONTRAST)`） | → `solid`，颜色用系统 `COLOR_WINDOW / COLOR_WINDOWTEXT`；原因“高对比度模式” |
| 省电模式开启（`SYSTEM_POWER_STATUS.SystemStatusFlag & 1`） | `acrylic / blur / liquidGlass` → `translucent`（保留颜色和不透明度）；原因“省电模式” |
| `SetWindowCompositionAttribute` 不可用或调用失败 | → `translucent`，不透明度至少 85%（满足 PRD R-AC5 对比度） |
| `clear` + `foreground=auto` 且背后亮度未知 | 文字按深浅色主题取色，并加文字阴影 |

监听 `WM_SETTINGCHANGE`（`ImmersiveColorSet`、`WindowsThemeElement`）和 `WM_POWERBROADCAST`，变化时重新解析。

### 4.4 Dock 的真模糊：背板窗口（方案 A，必须交付）

**问题**：Dock 窗口横跨整个屏幕底部（透明，靠窗口区域实现点击穿透），给它开 accent 会让整条屏幕底部都模糊。

**做法**：

- 新建窗口类 `AquaShell.DockBackdrop`：`WS_POPUP`，`WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT`（鼠标穿透，交互仍由 Dock 窗口处理），不在 Alt-Tab 出现，归 Dock 窗口所有（owner = Dock），Z 序**紧贴在 Dock 窗口下面**（`SetWindowPos(backdrop, dock_hwnd, …)`）。
- 窗口矩形 = 底板矩形（`dock_view.c:500-503` 算出的 `tray_left / tray_top / tray_w / tray_h`，屏幕坐标），窗口区域 = `CreateRoundRectRgn`（圆角 = 样式圆角）。只对这个窗口调用 accent。
- 区域裁剪没有抗锯齿：由 Dock 窗口在同一位置画一圈 **1–1.5 px 的抗锯齿描边 + 0.5 px 内侧过渡**盖住锯齿（描边不透明度为 0 时，仍画一圈与色调同色、alpha 40 的过渡线）。验收时 200% 放大截图检查圆角边缘。
- **同步移动**：底板宽度会随放大效果、增删图标、自动隐藏滑动而变化。新增 `as_dock_view_backdrop_rect(RECT *out)`，在 Dock 每次 `as_window_commit` 的同一帧里用 `SetWindowPos(SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOREDRAW)` + `SetWindowRgn(…, FALSE)` 更新背板。矩形没变就跳过（和 `sync_input_region` 一样先比较）。
  - 放大动画期间每帧都要更新；验收要求背板和底板**偏差不超过 1 px、延迟不超过 1 帧**（录屏逐帧检查）。如果实测跟不上：放大期间把背板固定成“最大放大宽度”，由 Dock 窗口在背板上画底板形状的遮罩（色调层不透明度临时 +15%），动画结束再收紧。这个降级方案要在报告里写明是否启用。
  - 自动隐藏滑出 / 滑入：背板随 `hide_shift` 同步移动；完全隐藏时 `ShowWindow(SW_HIDE)`。
- 全屏应用、多显示器切换、DPI 变化、Explorer 重启：背板跟随 Dock 窗口一起隐藏 / 重建。
- `solid / translucent / clear` 材质时不创建背板窗口（省资源）；从模糊类材质切过去时销毁。

**方案 B（可选，spike 0.5 天）**：

- 手写最小 WinRT ABI：`ICompositorDesktopInterop::CreateDesktopWindowTarget`、`ICompositor`（`CreateContainerVisual`、`CreateSpriteVisual`、`CreateHostBackdropBrush`）、`ICompositor5/6`（`CreateRoundedRectangleGeometry`、`CreateGeometricClip`）。窗口需要 `DwmSetWindowAttribute(DWMWA_USE_HOSTBACKDROPBRUSH = 17, TRUE)`。
- 好处：圆角抗锯齿、无需第二个窗口、可以用 `CompositionEffectBrush` 做可调模糊强度和饱和度（需要自己实现 `IGraphicsEffect` / `IGraphicsEffectD2D1Interop`）。
- 需验证：同一 HWND 上 DComp 目标和 WinRT 合成目标能否共存（前者 topmost=TRUE、后者 FALSE）；Win11 25H2（本机 26200）上行为；工作集增量。
- **通过标准**：Dock 上显示圆角抗锯齿的背后模糊，放大动画不掉帧，工作集增量 ≤ 4 MB。不通过就放弃，保留方案 A，并在报告里记录失败原因。

**菜单栏**：贴顶形态是整窗，直接对菜单栏窗口设置 accent（现状的推广）。悬浮形态（P2）复用背板窗口方案。

### 4.5 渲染 API 扩展（`render.h` / `render_backend.cpp`）

```c
typedef struct {
    int accent_state;           /* 0 关闭，3 毛玻璃，4 亚克力 */
    AsColor gradient;           /* accent 的色调 */
    BOOL dark_frame;
    AsCornerPreference corners;
} AsBackdropSpec;
BOOL as_window_set_backdrop(AsWindow *win, const AsBackdropSpec *spec);  /* as_window_set_acrylic 改为调用它 */

typedef struct {
    float radius;
    AsColor fill;
    AsColor border; float border_px;
    float shadow_alpha; float shadow_blur_px; float shadow_offset_y;
    float noise;                /* 0..1，平铺 64×64 噪点位图，全进程只生成一次 */
    float highlight;            /* 0..1，液态玻璃 */
    float edge;                 /* 0..1，液态玻璃 */
} AsPlateSpec;
/* 在 canvas_w×canvas_h 的表面上画一块“材质板”；阴影画在 margin 内 */
BOOL as_visual_render_plate(AsVisual *v, int canvas_w, int canvas_h, float x, float y, float w, float h, const AsPlateSpec *spec);
/* 液态玻璃的跟随鼠标高光：一个独立的小 visual，只改 transform 和 opacity，不重画 */
BOOL as_visual_render_specular_spot(AsVisual *v, int diameter_px, float intensity);
```

- 噪点纹理：64×64，单通道随机值映射成 alpha 0–8 的白 / 黑点，生成后存进一个全局 `ID2D1Bitmap`，用 `ID2D1BitmapBrush`（`D2D1_EXTEND_MODE_WRAP`）平铺。
- 外阴影：D2D `CLSID_D2D1Shadow` 效果（`d2d1effects.h` 已在工具链里）画到同一表面的外边距里；只在尺寸 / 圆角 / 阴影值变化时重画。
- **只在样式或尺寸变化时重画表面**；鼠标移动只动高光点的 transform。空闲时不得有任何帧。

### 4.6 液态玻璃的视觉配方（近似）

自下而上的层（都画在一个 `AsPlateSpec` 表面里，除了第 6 层）：

1. 背后模糊：`blur` accent（方案 B 时用 HostBackdrop + 轻模糊 + 饱和度 1.4）。
2. 色调：颜色 × 不透明度（默认 18%）。
3. **边缘厚度带**：沿边缘向内 `edge × 10 dp` 宽的环带，线性渐变从边缘 alpha 0.22 到内侧 0，模拟玻璃厚度带来的边缘提亮。
4. **镜面高光描边**：1.5 dp 描边，渐变方向从左上到右下：左上 alpha `0.55 × highlight`，中段 0.08，右下 `0.25 × highlight`。浅色主题下用白色，深色主题下也用白色但整体 ×0.7。
5. **内发光 + 底部内阴影**：顶部 40% 高度的白色线性渐变（alpha `0.10 × highlight` → 0）；底部 6 dp 的黑色渐变（alpha 0.08 → 0）。
6. **跟随鼠标的高光点**（`cursor_highlight`）：直径 = 底板高度 × 1.6 的径向渐变（中心 alpha `0.18 × highlight`），鼠标在 Dock 上方时水平跟随指针 x（120 ms 缓动），离开后 300 ms 淡出。只改 transform / opacity。
7. 外阴影：`shadow` 值，y 偏移 6 dp，模糊 24 dp。

Dock 图标本身不变。菜单栏用同一配方，但边缘厚度带只画底边。

### 4.7 前景色（文字、运行点）自动取色

- `foreground=auto` 时：估计“有效背景色” = 色调 × 不透明度 叠加在“背后亮度”上。
  - 背后亮度：对 `clear / translucent / blur / liquidGlass`，用 `IDesktopWallpaper::GetWallpaper` 取当前显示器壁纸，缩略图降采样到 64×36，取菜单栏 / Dock 所在区域的平均亮度（壁纸改变时重算，监听 `WM_SETTINGCHANGE SPI_SETDESKWALLPAPER`）。纯色壁纸用 `GetSysColor(COLOR_DESKTOP)`。幻灯片壁纸每次切换重算。拿不到就按主题取 0.15 / 0.9。
  - 选白字或黑字中对比度更高的一个；对比度仍 < 4.5 时自动给文字加 1 px 阴影，并在设置页提示“当前组合文字可能不清楚”。
- 应用窗口盖在菜单栏后面时背后亮度会变，v1 不跟随窗口（只看壁纸），这是已知限制。

### 4.8 预设

内置（只读，可“基于它新建”）：

| 预设 | 菜单栏 | Dock |
| --- | --- | --- |
| macOS 经典 | 亚克力，auto，82%，噪点 20 | 亚克力，auto，75%，圆角 20，描边 |
| 液态玻璃 | 全透明，文字 auto | 液态玻璃，auto，18%，高光 70，边缘 60，跟随鼠标高光 |
| Windows 11 | 亚克力，auto，70% | 毛玻璃，auto，60%，圆角 12 |
| 纯黑 | 纯色 #000000 100%，浅色文字 | 纯色 #101010 92%，圆角 22，无描边 |
| 极简透明 | 全透明 | 半透明，auto，35%，无描边，阴影 0 |
| 强调色 | 毛玻璃，accent，45% | 亚克力，accent，40% |

- 用户预设：最多 12 个，存在 `appearance.userPresets`；可重命名、删除。
- 导出：一个 `.aquatheme` 文件（UTF-8 JSON，内容 = `{ "name", "menuBar": AsSurfaceStyle, "dock": AsSurfaceStyle, "dockSize": {...}, "menuBarSize": {...} }`）。导入时校验并 `normalize`，未知字段忽略，数值越界钳制。**不包含**固定应用等其他配置。
- 当前样式和任何预设都不一致时，预设区显示“自定义”。

### 4.9 实时预览通道

- 设置进程拖动滑块 / 选颜色时，**不写盘**，而是向主进程窗口（`AquaShell.MenuBar`）发 `WM_COPYDATA`，`dwData = 'ASPV'`，内容 = `{ target: menuBar|dock|both, style: AsSurfaceStyle, size… }` 的固定二进制结构（带版本号和长度校验）。
- 主进程收到后**校验发送方是同一个 exe**（复用 `shell_host.c:839-847` 的做法），只在内存里套用，不改配置。
- 松开滑块、关闭取色器、或 600 ms 没有新的预览消息时，设置进程正常提交配置（`sp_commit`）。设置进程退出或崩溃时，主进程在 2 s 内没有收到提交就回到配置里的样式。
- 预览消息频率限制在每 16 ms 一条（设置进程内合并）。

### 4.10 验收标准

| ID | 标准 |
| --- | --- |
| L-AC1 | 6 种材质分别作用于菜单栏和 Dock，截图对比：`blur / acrylic / liquidGlass` 的 Dock 底板背后**确实模糊**（底板下放一张高对比度图片验证），底板外**不模糊** |
| L-AC2 | 颜色（auto / accent / 自定义 3 个）× 不透明度（0、40、100）× 材质 任意组合都正确显示，无崩溃无黑块 |
| L-AC3 | 拖动不透明度滑块，菜单栏 / Dock 在 ≤ 1 帧内跟随变化；松手后 `config.json` 只写一次 |
| L-AC4 | 放大动画、图标增删、自动隐藏滑动过程中，背板窗口与底板偏差 ≤ 1 px，录屏逐帧检查无“背板落后”现象；200% 放大截图圆角无明显锯齿 |
| L-AC5 | Dock 图标尺寸 32–96 连续可调，放大倍数 1.0–2.5 连续可调，工作区（最大化窗口底边）跟随 Dock 高度正确更新 |
| L-AC6 | 关闭 Windows“透明效果”→ 菜单栏和 Dock 立即变为纯色，设置页显示原因；重新打开后恢复所选材质 |
| L-AC7 | 高对比度主题、省电模式按 4.3 回退表正确回退 |
| L-AC8 | 全透明菜单栏在浅色壁纸上自动用黑字，深色壁纸上用白字；换壁纸后 ≤ 1 s 更新 |
| L-AC9 | 6 个内置预设一键应用正确；另存、重命名、删除用户预设；导出 `.aquatheme` 再导入得到完全相同的外观 |
| L-AC10 | 空闲 60 s 后：主进程工作集比改动前增加 ≤ 3 MB；CPU 0%；没有持续的合成帧（用现有内存测量方法和 `as_render_get_stats`） |
| L-AC11 | 全屏应用、多显示器切换、混合 DPI（100% / 150%）、Explorer 重启后，背板窗口位置和材质正确 |
| L-AC12 | 不回归：Dock 点击穿透、托盘图标拖动、角标、最大化窗口工作区 `0,35,2560,1350`（默认外观下） |

---

## 5. 功能 S：设置界面整体重设计

### 5.1 设计方向

参照 macOS 系统设置（Sonoma / Tahoe）的信息结构和视觉语言，但按钮、标题栏保留 Windows 的关闭 / 最小化习惯。关键词：**通透、层级清晰、所见即所得**。

### 5.2 视觉规范（设计令牌）

| 令牌 | 浅色 | 深色 | 说明 |
| --- | --- | --- | --- |
| 窗口背景 | Mica（`DWMSBT_MAINWINDOW`），回退 `#F2F2F5` | Mica，回退 `#1C1C1E` | 窗口失焦时 Mica 自动变实色，可接受 |
| 侧栏 | Mica Alt（`DWMSBT_TABBEDWINDOW`）+ 白 8% | Mica Alt + 白 4% | 侧栏延伸到标题栏区域（`DwmExtendFrameIntoClientArea`） |
| 卡片 | `#FFFFFF` 86% | `#2C2C2E` 80% | 圆角 12，1 px 描边黑 6% / 白 8% |
| 主文字 | `#1D1D1F` | `#F5F5F7` | |
| 次文字 | `#6E6E73` | `#98989D` | |
| 强调色 | 系统强调色（默认 `#007AFF`） | 系统强调色（默认 `#0A84FF`） | 开关、滑块、选中项、链接都用它 |
| 危险色 | `#FF3B30` | `#FF453A` | 只用于确认对话框和“−”按钮的悬停态 |
| 字体 | `Segoe UI Variable Text`，中文回退 `Microsoft YaHei UI`（DWrite 字体回退链） | 同左 | 页面标题用 `Segoe UI Variable Display` |
| 字号 | 页面标题 20 / 600；分组标题 13 / 600 次文字色；行标题 13.5；行说明 12；侧栏 13.5 | | |
| 间距 | 内容最大宽 680；左右边距 28；卡片间距 20；行高 44（单行）/ 58（带说明）；行内左右内边距 14 | | |
| 动效 | 悬停 80 ms；开关 / 分段滑块 160 ms 弹性缓动；页面切换 140 ms 淡入 + 6 px 上移；列表让位 160 ms | | 尊重“关闭动画”设置和系统“动画效果” |

### 5.3 窗口与侧栏

```
┌───────────────────────┬────────────────────────────────────────────────────┐
│ (Mica Alt 侧栏)        │  外观                                    ─  ▢  ✕   │
│ ┌───────────────────┐ │ ─────────────────────────────────────────────────── │
│ │ 🔍 搜索设置         │ │                                                    │
│ └───────────────────┘ │   (页面内容，见 5.4)                                │
│                       │                                                    │
│  [⚙] 通用              │                                                    │
│  [🎨] 外观      ◀选中   │                                                    │
│  [▭] Dock             │                                                    │
│  [☰] 菜单栏            │                                                    │
│  [▦] 启动台            │                                                    │
│  [🔍] 聚焦搜索          │                                                    │
│ ─────────             │                                                    │
│  [ⓘ] 关于 AquaShell    │                                                    │
└───────────────────────┴────────────────────────────────────────────────────┘
```

- 默认窗口 960×680，最小 760×520；侧栏宽 232。
- 侧栏图标：22×22 圆角 6 的**彩色方块**，里面是白色 Segoe Fluent Icons 字形（通用 灰 `#8E8E93`、外观 渐变蓝紫 `#5E5CE6→#0A84FF`、Dock 蓝 `#0A84FF`、菜单栏 青 `#30B0C7`、启动台 橙 `#FF9F0A`、聚焦搜索 灰蓝 `#64748B`、关于 灰 `#8E8E93`）。
- 选中项：强调色实心圆角条（圆角 8），文字白色；悬停：黑 / 白 6%。
- **搜索设置**：在侧栏顶部，输入时侧栏下方列出匹配的设置项（每个设置项注册关键词，如“透明”“亚克力”“图标大小”），点击跳到对应页并让该行闪烁高亮 1 s。输入法复用 `render/tsf_input.cpp`。**P2**（A5 末尾做，时间不够可推迟）。
- 标题区：内容区顶部 52 dp 高，显示页面标题；Windows 标题按钮保留在右上角。

### 5.4 “外观”页（新增，核心页面）

```
外观
┌──────────────────────────────────────────────────────────────────┐
│                       实时预览（16:9，圆角 12）                    │
│   ┌──────────────────────────────────────────────────────────┐   │
│   │▔▔ 菜单栏（用当前材质画）▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔ 12:30 │   │
│   │              （当前壁纸缩略图，已模糊处理）                   │   │
│   │                                                          │   │
│   │            ╭──────────────────────────────╮              │   │
│   │            │  ◼  ◼  ◼  ◼  ◼  │  ◼  ◼   │  ← 迷你 Dock  │   │
│   │            ╰──────────────────────────────╯              │   │
│   └──────────────────────────────────────────────────────────┘   │
└──────────────────────────────────────────────────────────────────┘

预设
 ┌──────┐ ┌──────┐ ┌──────┐ ┌──────┐ ┌──────┐ ┌──────┐ ┌──────┐
 │ 缩略 │ │ 缩略 │ │ 缩略 │ │ 缩略 │ │ 缩略 │ │ 缩略 │ │  ＋  │   ← 横向滚动卡片
 └──────┘ └──────┘ └──────┘ └──────┘ └──────┘ └──────┘ └──────┘
 macOS经典 液态玻璃 Windows11  纯黑    极简透明  强调色   存为预设

            [ 菜单栏 | Dock ]          菜单栏与 Dock 使用相同外观  (●─)

材质
 ┌─────┐ ┌─────┐ ┌─────┐ ┌─────┐ ┌─────┐ ┌─────┐
 │     │ │     │ │     │ │     │ │     │ │     │   ← 每张卡是该材质的小样
 └─────┘ └─────┘ └─────┘ └─────┘ └─────┘ └─────┘
  纯色   半透明  毛玻璃  亚克力  液态玻璃 全透明

┌ 颜色 ─────────────────────────────────────────────────────────────┐
│ 色调          (自动) (强调色) ● ● ● ● ● ● ● ●  (＋自定义)            │
│ 不透明度      ━━━━━━━━━●──────────────  40%                         │
│ 文字颜色      [ 自动 | 浅色 | 深色 ]                                 │
└──────────────────────────────────────────────────────────────────┘
┌ 形状与质感（只显示当前材质相关的项）───────────────────────────────┐
│ 圆角          ━━━━━━━━━━━●────────  20                             │
│ 描边          (●─)     ━━━━●──────  30%                            │
│ 阴影          ━━━━━●──────────────  30%                            │
│ 高光          ━━━━━━━━━━━━●───────  70%     （液态玻璃）             │
│ 边缘厚度      ━━━━━━━━━●──────────  60%     （液态玻璃）             │
│ 跟随鼠标高光   (●─)                         （液态玻璃）             │
│ 噪点          ━━━●────────────────  20%     （亚克力）               │
│ 模糊强度      ━━━━━━━━●───────────  50%     （仅方案 B 可用时显示）   │
└──────────────────────────────────────────────────────────────────┘
 ⓘ Windows 已关闭透明效果，当前显示为纯色。[打开 Windows 设置]   ← 有回退时才出现

                                     [ 导入… ]  [ 导出… ]  [ 恢复默认 ]
```

- 实时预览：壁纸缩略图（`IDesktopWallpaper`）在设置进程内用 D2D 高斯模糊效果模拟背后模糊；菜单栏和 Dock 小样调用和主进程**同一个** `as_visual_render_plate` 配方（设置用 D2D 画布，所以把配方写成同时支持 `AsCanvas` 的函数），保证预览与真实效果一致。
- “菜单栏 | Dock” 分段切换编辑对象；“使用相同外观”打开时分段隐藏，改动同时作用于两者（尺寸类参数除外）。
- 材质卡片：96×64，圆角 10，选中时强调色 2 px 外框 + 右下角勾。
- 颜色：8 个预设色板（红 / 橙 / 黄 / 绿 / 青 / 蓝 / 紫 / 石墨）+“自定义”。自定义弹出取色器浮层（见 5.6）。
- 渐进显示：只显示当前材质有效的参数，切换材质时行高动画展开 / 收起 160 ms。

### 5.5 Dock 页（重排）

```
Dock
┌ 大小与位置 ────────────────────────────────────────────────────────┐
│ 图标大小        ◼ ━━━━━━━━●──────────── ◼   48                      │
│ 放大效果        (●─)                                                │
│ 最大放大倍数    ━━━━━━━━━━●─────────  1.8×                           │
│ 放大影响范围    [ 小 | 中 | 大 ]                                     │
│ 显示在          [ 主显示器 | 鼠标所在显示器 ]                          │
│ 自动隐藏        (─●)  鼠标移到屏幕底部时滑出                           │
└──────────────────────────────────────────────────────────────────┘
┌ 行为 ─────────────────────────────────────────────────────────────┐
│ 显示运行指示点 / 显示未固定的运行中应用 / 显示回收站 / 点击前台应用时最小化 │
└──────────────────────────────────────────────────────────────────┘
┌ 新消息 ───────────────────────────────────────────────────────────┐
│ 显示角标 / 角标样式 / 新消息跳动（保留现有三项）                       │
└──────────────────────────────────────────────────────────────────┘
已固定的项目                                           外观设置 ›（跳到外观页）
┌──────────────────────────────────────────────────────────────────┐
│ ≡  [微信图标]   微信                                         ⊖     │ ← ⊖ 只在悬停时出现
│ ≡  [Edge图标]   Microsoft Edge                               ⊖     │
│ ≡  [记事本]     记事本                                        ⊖     │
│ ≡  [⚠ 图标]     旧工具       目标不可用 · 点击重新定位          ⊖     │
│ ── 文件区 ──────────────────────────────────────────────────────── │
│ ≡  [文件夹]     下载                                          ⊖     │
│ ≡  [地球]       GitHub      github.com                       ⊖     │
│                                                                    │
│      ┄┄┄┄┄ 把应用、文件、文件夹或网址拖到这里 ┄┄┄┄┄                  │ ← 拖入时高亮
├──────────────────────────────────────────────────────────────────┤
│  ＋  −                                             恢复默认…        │ ← macOS 列表底栏
└──────────────────────────────────────────────────────────────────┘
```

- 每行：拖动手柄 ≡（悬停时出现）、28 px **真实图标**（从 `icon_cache` 读取，设置进程后台线程加载，未加载完先显示淡灰圆角方块）、名称、一行说明（只对文件 / 网址 / 失效项显示，普通应用不显示路径，减少噪音）。
- 排序：直接拖动行（160 ms 让位动画），也支持选中后 Alt+↑/↓。
- 删除：悬停出现 ⊖，或选中后按 Delete，或底栏“−”。
- 失效项：图标叠警告徽标 + 次文字“目标不可用 · 点击重新定位”，点击打开文件选择器替换目标。
- “＋”菜单见 3.6；“恢复默认…”走现有确认对话框。
- 内部系统项（启动台、AquaShell 设置）不能删除时，⊖ 不出现，名称后显示小锁。

### 5.6 新控件清单（`settings_panel.c` 拆分）

`settings_panel.c` 已有 1606 行，重做时拆成：

| 新文件 | 内容 |
| --- | --- |
| `src/panels/sp_widgets.c/.h` | 开关、分段（滑动选中块）、**滑块**（轨道 4 dp、旋钮 20 dp 带阴影、拖动时显示数值气泡、键盘 ←/→ 步进、Shift 大步进）、色板行、材质卡片、预设卡片（横向滚动）、弹出按钮、列表行（手柄 / 图标 / ⊖）、列表底栏 ＋−、信息条 |
| `src/panels/sp_color_picker.c/.h` | 取色浮层：饱和度 / 亮度方块 + 色相条 + `#RRGGBB` 输入框 + 最近使用 8 色；Esc 取消，点外面确认 |
| `src/panels/sp_preview.c/.h` | 外观页实时预览（壁纸缩略图 + 迷你菜单栏 + 迷你 Dock） |
| `src/panels/sp_pages_*.c` | 每页一个文件：`general / appearance / dock / menubar / launchpad / search / about` |
| `src/panels/sp_anim.c` | 设置界面用的小动画表（开关旋钮、分段、行展开、列表让位、页面切换），基于 `render/anim.c` |

- 即时模式框架（`ui_item` / 测量-绘制-点击三遍）保留，新增“拖动捕获”（`SetCapture` + 当前拖动控件 id），供滑块、列表拖动、取色器使用。
- 所有新控件支持键盘焦点（Tab 顺序、焦点环 2 dp 强调色）和 UI Automation 名称（至少 `SetWindowTextW` 级别的可访问名称不做要求，但焦点环必须有）。

### 5.7 其他页面的改动要点

- **通用**：外观模式改为三张缩略图卡片（浅色 / 深色 / 自动）；新增“强调色”色板（跟随系统 + 8 色，影响设置界面和 AquaShell 所有弹出层的强调色）；其余开关保留。
- **菜单栏**：顶部加“高度”滑块和“外观设置 ›”入口；菜单栏图标列表（M1 做的托盘列表）改用新列表行（真实托盘图标、拖动排序、显示 / 隐藏开关）。
- **启动台 / 聚焦搜索**：只换控件，不改功能。
- **关于**：居中大 Logo（96 px）、版本号、构建信息、“检查日志文件夹”“打开配置文件夹”两个链接按钮、MIT 许可链接。

### 5.8 验收标准

| ID | 标准 |
| --- | --- |
| S-AC1 | 浅色 / 深色两套截图与 5.2–5.5 规范一致（字号、间距、圆角、颜色抽查 10 处，误差 ≤ 1 dp） |
| S-AC2 | 固定项列表显示真实图标；打开设置 ≤ 300 ms 内首屏可见，图标在 500 ms 内全部加载完 |
| S-AC3 | 列表拖动排序、⊖ 删除、＋ 三种添加方式、拖文件进列表，全部生效并与 Dock 同步 |
| S-AC4 | 所有滑块支持鼠标拖动、点击轨道跳转、键盘步进；数值气泡正确 |
| S-AC5 | 取色器选色、输入 `#RRGGBB`、最近使用色都可用；非法输入不生效且有提示 |
| S-AC6 | 外观页预览与桌面上真实菜单栏 / Dock 的材质一致（并排截图对比，颜色差 ΔE ≤ 5，模糊为模拟不要求一致） |
| S-AC7 | 窗口缩放到最小 760×520 时无重叠、无截断；150% DPI 下清晰 |
| S-AC8 | 打开“关闭动画”后所有设置界面动画立即完成 |
| S-AC9 | 原设置页每一项都能在新界面找到（附对照表：旧位置 → 新位置） |
| S-AC10 | 设置进程空闲工作集 ≤ 25 MB；关闭后主进程无残留 |
| S-AC11 | （P2）侧栏搜索“透明”能列出“不透明度”“材质”，点击跳转并高亮 |

---

## 6. 配置文件 schema 汇总（新增字段全部可选、有默认值）

```jsonc
{
  "appearance": {                          // 新的顶层对象
    "linked": true,                        // 菜单栏与 Dock 使用相同外观
    "menuBar": {                           // AsSurfaceStyle
      "material": "acrylic",               // solid | translucent | blur | acrylic | liquidGlass | clear
      "tint": "auto",                      // auto | accent | "#RRGGBB"
      "opacity": 75,                       // 0..100
      "foreground": "auto",                // auto | light | dark
      "cornerRadius": 0,
      "border": true, "borderOpacity": 30,
      "shadow": 0,
      "highlight": 0, "edgeThickness": 0, "cursorHighlight": false,
      "noise": 20,
      "blurStrength": 50
    },
    "dock": { /* 同上；默认 translucent / auto / 75 / cornerRadius 20 / shadow 30（与现状一致） */ },
    "preset": "macos-classic",             // 当前预设 id；被改动后变为 "custom"
    "userPresets": [ { "id": "u-1", "name": "我的蓝色", "menuBar": {}, "dock": {}, "dockSize": {}, "menuBarSize": {} } ],
    "accentColor": "system"                // 设置界面与弹出层强调色：system | "#RRGGBB"
  },
  "dock": {
    "iconSize": 48,                        // 已有；范围改为 32..96，步进 2
    "magnificationMaxScale": 1.8,          // 已有；范围改为 1.0..2.5
    "padding": "standard",                 // compact | standard | roomy
    "pinned": [
      { "id": "", "name": "", "kind": "lnk", "target": "", "zone": "apps" }
      // kind 新增取值："shellitem"（虚拟文件夹等）、"document"、"folder"、"url"
      // zone 新增："apps"（默认）| "files"
    ]
  },
  "menuBar": {
    "height": 24,                          // 已有；范围 24..40
    "style": "attached"                    // attached | floating（P2）
  }
}
```

- 新的默认值必须与现状**完全等价**（升级后用户看不出变化）：菜单栏 `acrylic / auto` 对应 `menubar_view.c:99` 的色调（alpha 186–198，约 75%）；Dock `translucent / auto / 75%` 对应 `dock_view.c:507` 的无模糊底板。想要 Dock 真模糊，用户选“亚克力”材质或“macOS 经典”预设。
- `appearance` 是新的顶层字段：必须正式加进 `AsConfig` 并实现解析、写出（`extra_root_fields` 只是兜底）。`AS_CONFIG_SCHEMA_VERSION` 不升级；未知值由 `as_config_normalize` 归一化。
- 单测：解析 → 写出 → 再解析相等；所有数值越界钳制；`tint` 非法字符串回落 `auto`；`.aquatheme` 导入同样走这套。

---

## 7. 里程碑

一次只做一个里程碑。每个里程碑：`-Werror` 零警告编译、单测通过、按验收表手测、**本地 commit（不 push）**，然后停下汇报。

| 顺序 | 里程碑 | 内容 | 估计 |
| --- | --- | --- | --- |
| A1 | Dock 任意固定 | 3.2–3.6：拖放目标重写（Shell 项目列表 / 文件路径 / 网址，效果协商，拖动图像），`pin_resolve`（分类、`.lnk` 解析、去重），应用区 / 文件区，让位动画，自动隐藏时拖动弹出，拖到图标上“用它打开”，`kind/zone` 配置；设置页先把旧的“添加应用…”改成接受任意文件（新界面在 A5） | 2 天 |
| A2 | 材质系统核心 + 菜单栏 | `surface_style`（模型、解析、回退、对比度，全单测）；`appearance` 配置读写；`as_window_set_backdrop`、`as_visual_render_plate`（渐变、描边、噪点、阴影）；菜单栏接入 6 种材质和前景色自动取色（含壁纸亮度）；系统透明效果 / 高对比度 / 省电监听 | 2 天 |
| A3 | Dock 材质 + 液态玻璃 | 方案 B spike（0.5 天，记录结论）→ 背板窗口（方案 A）及同步移动 → Dock 接入 6 种材质 → 液态玻璃配方与跟随鼠标高光 → 尺寸滑块范围扩展（图标、放大、内边距） | 2.5 天 |
| A4 | 设置控件库 | 拆分 `settings_panel.c`；Mica 窗口与新侧栏；新控件（滑块、色板、取色器、材质 / 预设卡片、图标列表行与拖动、底栏 ＋−、动画）；键盘焦点 | 2.5 天 |
| A5 | 设置页面重排 + 外观页 | 各页按第 5 节重排；外观页（实时预览、预设、导入导出）；实时预览 IPC（4.9）；固定项列表接 A1 的能力；旧→新对照表；（P2）侧栏搜索 | 2.5 天 |
| A6 | 打磨与回归 | 多显示器 / 混合 DPI / 全屏 / Explorer 重启下的背板窗口；内存与 CPU 测量（L-AC10、S-AC10）；（P2）悬浮菜单栏；全量回归 | 1 天 |

依赖：A2 → A3；A4 → A5；A5 依赖 A1–A3 的能力。A1 独立，**建议最先做**（用户最直接的痛点，半天就能看到效果）。A2/A3 做完后即使没有新设置界面，也可以通过直接改 `config.json` 验证外观。

合计约 12.5 天。

---

## 8. 风险清单

| 风险 | 影响 | 缓解 |
| --- | --- | --- |
| 背板窗口跟不上 Dock 放大动画 | 模糊区域和底板错位、抖动 | 同帧 `SetWindowPos`；比较后才更新；降级为“动画期间背板取最大宽度 + 遮罩”（4.4）；L-AC4 录屏检查 |
| 窗口区域裁出的圆角有锯齿 | 精致度下降 | 上层抗锯齿描边覆盖；方案 B 成功则彻底解决 |
| `SetWindowCompositionAttribute` 是未公开 API，未来版本可能变化 | 模糊消失 | 已在现网使用（现有菜单栏）；失败自动回退 `translucent`（4.3） |
| 方案 B 手写 WinRT ABI 出错 | 崩溃 | 只在 spike 通过后启用；`QueryInterface` 成功后才调用；配置 `appearance.compositionMode: "auto" | "legacy"` 可强制回到方案 A |
| 全透明 / 低不透明度时文字看不清 | 可用性问题 | 4.7 自动取色 + 文字阴影 + 设置页警告 |
| 拖放返回了 MOVE | **用户文件被移走** | 代码里只允许 LINK / COPY；P-AC9 专门验证；代码审查重点 |
| `.lnk` 解析触发网络访问（目标在离线网络盘） | 拖入卡顿 | `IShellLink::Resolve` 用 `SLR_NO_UI | SLR_NOSEARCH | SLR_NOTRACK | SLR_NOLINKINFO`，只读 `GetPath(SLGP_RAWPATH)`；整个解析在后台 STA 线程，超时 1 s 就按“目标不可用”处理 |
| 设置界面重写丢功能 | 用户找不到原设置 | S-AC9 对照表；先拆分再重排，每页完成后对照旧截图 |
| 内存增长 | 违背“几十 MB”目标 | 噪点纹理全局一份；阴影位图只缓存当前尺寸；背板窗口只在模糊类材质时存在；L-AC10 / S-AC10 |
| 壁纸亮度采样读大图 | 启动变慢 | 用 `IShellItemImageFactory` 取 256 px 缩略图，后台线程 |

---

## 9. 测试计划

- **单测**（`tests/m0_tests.zig`）：
  - `pin_resolve` 纯逻辑部分：扩展名 → 分类；`identity` 生成与去重（同一 exe 不同 `.lnk`、大小写、AUMID）；`zone` 选择；网址规范化（大小写、末尾斜杠、`www.`）。
  - `surface_style`：默认值；normalize 钳制；resolve 的回退表（每一行）；对比度计算（WCAG 样例：黑白 21:1）；前景色自动选择；方案 A 下 `blur_strength` 被忽略。
  - 配置往返（第 6 节全部新字段）；`.aquatheme` 导入导出往返；非法文件拒绝。
  - 预览 IPC 消息的编解码与长度 / 版本校验。
- **测试程序**（`tests/tools/`，不进发布包）：
  - `drop_source_probe`：一个能按指定格式（只给 `CF_HDROP`、只给 `CFSTR_SHELLIDLIST`、只给网址、只允许 COPY）发起 OLE 拖动的小窗口，用于 P-AC1–P-AC9 的可重复测试。
  - `backdrop_probe`：在屏幕底部显示高对比度棋盘格图片，用于 L-AC1 / L-AC4 判断模糊范围和边缘。
- **手测**：按 P / L / S 三张验收表逐项；开始菜单、浏览器地址栏的拖动只做观察，不修改用户的开始菜单和浏览器设置。
- **回归**（每个里程碑）：Dock 点击穿透、隐藏系统任务栏、托盘宿主与托盘拖动、角标、跳转列表右键菜单、最大化工作区、开机自启、Explorer 重启、Dock 自动隐藏。

---

## 10. 给实施 agent 的硬约束

1. **开工前**：`git status` 里有未提交的 M4 角标改动和被删除的 `PRD.md`。**不要丢弃、不要还原、不要 stash 后忘记恢复**。先确认它们能编译通过；如果是一个完整的里程碑，就先单独提交为 `feat(m4): …`（`PRD.md` 的删除不在本任务范围内，不要一起提交，留给用户决定）；如果编译不过，停下来汇报，不要开始 A1。
2. **先读**：`PRD-native.md` §0、§14，`docs/TASK-tray-dock-notifications.md` 第 5 节（Dock 固定现状），再读本任务书。
3. **备份**：改任何文件前复制为 `<文件>.bak-<YYYYMMDD-HHMM>`；构建前备份 `zig-out\bin\AquaShell.exe`。`.gitignore` 已忽略 `*.bak-*`。
4. **构建**：`%LOCALAPPDATA%\AquaShellDev\toolchain\zig-x86_64-windows-0.15.2\zig.exe build`，`-Wall -Wextra -Werror` 零警告；新 `.c/.cpp` 加进 `build.zig`；纯逻辑模块加进 `tests/m0_tests.zig`。
5. **重启**：先 `zig-out\bin\AquaShell.exe --quit`，确认进程退出后再启动新的 exe。用户经常在用这台电脑：不要关闭、移动或操作用户自己的应用窗口；测试用自己的测试程序。
6. **不能破坏**：Dock 点击穿透（`sync_input_region`）；隐藏系统任务栏；菜单栏托盘宿主的转发和 Z 序守卫；AppBar 工作区修复（2560×1440、125% 下默认外观工作区 `0,35,2560,1350`）；托盘拖动；角标；跳转列表。
7. **禁止**：注入或 hook 其他进程；拖放返回 `DROPEFFECT_MOVE`；修改、移动、删除用户拖入的文件；修改开始菜单、浏览器或 Windows 个性化设置（只读）；默认要求管理员；读取 `C:\Users\15706\.openmausbot\` 下的任何文件；修改 `D:\Trae CN`。
8. **提交**：每个里程碑一个本地 commit（中英文说明），不 push，不改写历史。
9. **汇报**：改动文件及行号、验收表逐项结果（实测数据或截图路径）、方案 B spike 结论（A3）、默认外观与改动前截图对比（A2、A3）、备份清单、已知问题。界面类里程碑（A4、A5）附浅色和深色截图。

---

## 11. 可直接粘贴的开工提示词

```
你要在 AquaShell 原生主线（Windows，Zig 0.15.2 构建，C/C++；仓库 C:\Users\15706\Desktop\macOS）实现三组功能：Dock 任意快捷方式固定；菜单栏和 Dock 外观自定义（纯色/半透明/毛玻璃/亚克力/液态玻璃/全透明 × 颜色 × 不透明度 × 圆角/描边/阴影/高光/噪点 × 尺寸，自由组合，带预设和实时预览）；设置界面按 macOS 系统设置风格整体重做。

先完整阅读：
1) docs\TASK-dock-pin-appearance-settings.md（本次任务书：现状代码定位、设计、验收标准、里程碑 A1–A6）
2) PRD-native.md 的 §0 和 §14
3) docs\TASK-tray-dock-notifications.md 第 5 节

开工第一步按任务书 §10 第 1 条处理工作区里未提交的 M4 改动（不要丢弃，PRD.md 的删除不要提交）。然后只做里程碑 A1（Dock 任意固定）。做完后停下来，按 §10 第 9 条汇报，等我确认再继续 A2。

硬性要求：
- 改任何文件前先备份为 <文件>.bak-<YYYYMMDD-HHMM>；构建前备份 zig-out\bin\AquaShell.exe。
- 构建：%LOCALAPPDATA%\AquaShellDev\toolchain\zig-x86_64-windows-0.15.2\zig.exe build，-Werror 零警告；纯逻辑模块要有单测。
- 重启：先 zig-out\bin\AquaShell.exe --quit，再启动新的 exe。不要碰用户正在用的应用窗口。
- 拖放永远不能返回 DROPEFFECT_MOVE，不能移动或删除用户拖入的文件。
- 不能破坏：Dock 点击穿透、隐藏系统任务栏、托盘宿主、最大化工作区（0,35,2560,1350）、托盘拖动、角标、跳转列表。
- 禁止注入或 hook 其他进程、禁止默认要求管理员、禁止读取 C:\Users\15706\.openmausbot\ 下的文件、不要动 D:\Trae CN。
- 每个里程碑一个本地 commit，不要 push，不要改写历史。
```
