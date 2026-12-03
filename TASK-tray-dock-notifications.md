# 任务书：菜单栏托盘自定义 · 新消息提示（托盘与 Dock 统一角标）· Dock 自由固定 · Dock 跳转列表

> 仓库：`C:\Users\15706\Desktop\macOS`（AquaShell 原生主线，Zig 构建 + C/C++）
> 基线：`main` @ `bfa8a5b`（feat: native Zig/C AquaShell mainline）
> 上位文档：`PRD-native.md`（尤其 §0.1 已定决策、§0.2 硬规则、§14 已知陷阱）。**本任务书与 PRD 冲突时，以 PRD 的硬规则为准**（例如：禁止注入 explorer.exe、禁止默认要求管理员）。
> 文中 `文件:行号` 指向 `bfa8a5b` 的代码，行号可能有几行偏差，请以函数名为准。
> 本文写于 2026-11-30，只做设计，不含实现。修订 r2（2026-11-30 19:10）：按用户澄清，“有通知显示通知”是指 **Dock 图标和菜单栏托盘图标一样显示新消息提示**，不做通知横幅或通知中心；原 F5 已删除，Dock 角标并入 F2。

---

## 目录

0. 一页摘要（结论先行）
1. 背景与现状（含代码定位）
2. 目标 / 非目标
3. 功能 F1：菜单栏托盘图标自由排序 + 拖入折叠区隐藏
4. 功能 F2：统一新消息提示（同一套信号同时驱动托盘图标和 Dock 图标）
5. 功能 F3：Dock 自由添加 / 固定 / 排序 / 移除
6. 功能 F4：Dock 右键 = 应用自己的跳转列表 + macOS 选项
7. 配置文件 schema 汇总
8. 里程碑（建议顺序与工作量）
9. 风险清单
10. 给实施 agent 的硬约束
11. 测试计划汇总
12. 可直接粘贴的开工提示词

---

## 0. 一页摘要（结论先行）

| 需求 | 可行性 | 推荐方案 |
| --- | --- | --- |
| 托盘图标拖拽排序、拖进折叠区隐藏、拖出来恢复 | ✅ 完全可行，图标数据都在我们手里 | **直接拖动**（6 dp 阈值，和 Dock 一致），同时支持 **Alt+拖动**（立即进入拖动，类似 macOS 的 ⌘+拖动）。鼠标按下先**不发**给应用，松手时没超过阈值才补发“按下+抬起”，单击、双击、右键都不受影响。顺序和隐藏状态按 **exe 名 + GUID/uID** 持久化 |
| 微信等有新消息时，**菜单栏托盘图标和 Dock 图标都显示“有消息”样式** | ✅ 可行，但**大多拿不到准确数字** | 一个统一的“注意力服务”汇总 4 种信号：①托盘图标闪烁（微信就是这种）；②`FlashWindowEx` 任务栏闪烁（`HSHELL_FLASH`）；③`ITaskbarList3::SetOverlayIcon` 角标图标（Telegram、Teams、Outlook 等）；④窗口标题里的数字。按“同一个应用”（AUMID / exe 完整路径 / 所属进程）合并后，**同时**驱动托盘图标的红点和 Dock 图标右上角的 macOS 风格红色角标；能解析出数字时显示数字，否则显示红点。可选：第一次出现提示时 Dock 图标跳动一次。激活该应用时清除 |
| Dock 自由添加 / 固定 / 排序 / 移除 | ✅ 大部分**已经实现** | 补上缺的入口：启动台“添加到 Dock”、从启动台拖到 Dock、把运行中未固定的图标拖进固定区来固定、`.url` / `.appref-ms` 文件、按 AUMID 固定 UWP 应用 |
| Dock 右键显示应用自己的跳转列表（像截图里 Chrome 的“常去网站 / 最近关闭的标签页 / 任务”） | ⚠️ 可行，但**没有公开 API** | **首选**：进程内创建系统自带的 COM 对象 `CLSID_DestinationList` 和 `CLSID_AutomaticDestinationList`，查询它们的**内部接口**（Open-Shell 开始菜单用的就是这套，MIT 许可，不需要注入）。**兜底**：只读解析 `%APPDATA%\Microsoft\Windows\Recent\{Custom,Automatic}Destinations\*.{custom,automatic}Destinations-ms`（格式公开，取证社区有完整文档）。执行条目时用 `IShellLink` / `IShellItem` 的默认动作 |

**已发现、需要先验证的回归**（建议在 M3 一起修）：AquaShell 从 `bfa8a5b` 开始自己持有最前面的 `Shell_TrayWnd`（`src/shell/tray_host.c`）。shell32 实现 `ITaskbarList*` 时，是先用 `FindWindow("Shell_TrayWnd")` 找到窗口，再读它的窗口属性 `"TaskbandHWND"`，把消息发给属性指向的那个窗口。我们的窗口上**没有这个属性**，所以很可能**所有应用的任务栏进度条、角标、缩略图按钮都没有送到 Explorer**（任务栏是隐藏的，所以平时看不出来）。M3 的“ITaskbarList 中继”顺带修好它。

---

## 1. 背景与现状（含代码定位）

### 1.1 菜单栏托盘（上一轮刚做完）

- `src/shell/tray_host.c` / `.h`：AquaShell 创建一个隐藏的、置顶的 `Shell_TrayWnd`，接收 `Shell_NotifyIcon` 发来的 `WM_COPYDATA`。图标被记录下来，再**原样转发给 Explorer**。
  - `AsTrayIcon` 结构见 `tray_host.h`，字段有 `serial/owner/uid/guid/icon/icon_gen/hidden/pid/tip/exe[64]/screen_rect`。注意 `exe` 现在**只存了文件名**，见 `exe_name_for_pid` `tray_host.c:126`。
  - 处理添加、修改、删除：`handle_notify_copydata` `tray_host.c:350`（NIM_ADD :374，NIM_MODIFY :403，NIM_DELETE :412）。每次 `NIF_ICON` 都会让 `icon_gen++`（`apply_fields` `tray_host.c:322-331`）。**闪烁检测正好可以挂在这里。**
  - 哪些图标可见：`is_visible_entry` `tray_host.c:158`、`visible_entry` :167。顺序就是 `g_icons[]` 的添加顺序，**目前没有任何用户自定义排序**。
  - 鼠标转发：`as_tray_host_mouse` `tray_host.c:528`。`WM_LBUTTONDOWN` 一到就立刻 `send_callback`（:543-560），双击也在这里识别。**加拖拽时必须改这里：按下先延迟发送。**
  - 自家 AppBar 调用的绕行（上一轮修的“最大化遮住菜单栏”）：`as_tray_host_appbar_bypass_begin/end` `tray_host.c:291/300`，Z 序守卫 `ensure_first_in_zorder` :249。**不能破坏。**
- `src/ui/menubar_view.c`：
  - `layout_tray_icons` `menubar_view.c:220-286`：从右往左摆放。`i=0` 在最右边，放不下的进入折叠箭头（`g_tray_overflow_start`）。
  - 命中 ID：`AS_BAR_TRAY_BASE = 100`、`AS_BAR_TRAY_CHEVRON = 99`、`AS_BAR_TRAY_MAX_SHOWN = 24`（`menubar_view.h:21-23`）。
- `src/ui/tray_overflow.c`：折叠弹出层。
  - `as_tray_overflow_toggle` `tray_overflow.c:372`，`pop_proc` :277（鼠标处理 :305 附近），格子布局 `pop_cell_rect` :180。
- `src/shell/shell_host.c`：
  - `route_tray_mouse` `shell_host.c:1066`：菜单栏上托盘区的鼠标事件从这里分发。
  - `sync_tray_host` :1252：根据配置启动或停止托盘宿主。
  - `k_msg_tray_changed = WM_APP+19`（:87），处理在 :1884。
- 配置：`menu_bar.tray_icons`，JSON 键 `menuBar.trayIcons`。
  - 解析在 `config.c:803`，写出在 :1062，默认值在 :103。
  - 设置开关在 `settings_panel.c:937`（`page_menubar` :926）。

### 1.2 Dock

- 固定项：`AsPinnedApp`（`config.h`），字段有 id/name/kind/target/args/working_directory/**app_user_model_id**/icon_cache_key。最多 `AS_MAX_PINNED_APPS = 48` 个。
  - 解析 `parse_pinned_array` `config.c:634`，`parse_dock_field` :683。
- 已有的交互：
  - 拖拽排序、拖出约 80 dp 取消固定：`dock_view.c`，`k_drag_threshold_dp = 6` :19，`k_remove_distance_dp = 80` :20，`as_dock_view_move` :864，`as_dock_view_lbutton_up` :980，结果是 `AS_DOCK_ACTION_REORDER / UNPIN`。
  - 拖入 `.exe/.lnk` 来固定：`ui/dock_drop.c`（`as_dock_drop_is_droppable_path` :9 **只认 .exe/.lnk**），回调 `on_dock_files_dropped` `shell_host.c:682`，注册在 :2600。
  - 配置变更走纯函数：`as_pins_reorder / as_pins_remove_by_id / as_pins_insert`（`apps/dock_actions.h`）。
  - 右键菜单 `show_dock_context_menu` `shell_host.c:899-985`，目前的项有：
    - 窗口列表（`k_cmd_win_base`）
    - 打开 / 显示
    - 从 Dock 中移除 / 保留在 Dock 中（`k_cmd_unpin` / `k_cmd_pin` → `pin_running_item_by_key` :659）
    - 在资源管理器中显示
    - 退出
    - Dock 设置
  - 菜单命令分发在 :749-865。
  - **Dock 点击穿透修复**：`sync_input_region` `dock_view.c:345`（调用点 :556）。**不能破坏。**
- 运行中窗口与 AUMID：`apps/window_scan.c`
  - 窗口级 `PKEY_AppUserModel_ID` 在 :30
  - `GetApplicationUserModelId` 函数指针在 :82
  - 窗口 → AUMID 缓存 `g_wnd_aumid_cache` 在 :102
  - `.lnk` 里的 AUMID 在 `apps/shortcut_reader.c:12-78`
- 启动台：`panels/launchpad_panel.c`，在 AquaShell 主进程内运行。
  - 右键菜单 `lp_show_context_menu` :1150，现有项：打开 / 前移 / 后移 / 从启动台移除 / 添加应用…，**没有“添加到 Dock”**。
- 自绘菜单：`ui/popup_menu.c/.h`。
  - `AsMenuEntry` 字段：text/hint/command_id/enabled/checked/bold/danger/separator。
  - 上限 `AS_MAX_POPUP_MENU_ITEMS = 40`。
  - **不支持**分组标题、每项图标、子菜单。

### 1.3 新消息信号相关现状

- 代码里**没有**任何“新消息 / 未读 / 角标”逻辑。Dock 只画运行点（`dock_view.c`，`show_running_indicator`），托盘图标原样显示应用给的图标。
- 也**没有**使用 `RegisterShellHookWindow`、`HSHELL_FLASH` 或 `TaskbandHWND`（已 grep 确认）。
- Dock 已有“跳动”动画，用于启动反馈：`as_dock_view_start_bounce / stop_bounce / is_key_bouncing`（`dock_view.h`，PRD A6）。**提示跳动直接复用它。**

---

## 2. 目标 / 非目标

### 2.1 目标

1. 菜单栏托盘图标可以拖拽排序。拖到折叠箭头上或折叠弹出层里就隐藏，拖回菜单栏就显示。重启电脑或 AquaShell、应用重开之后，顺序和隐藏状态都保持不变。
2. 微信等应用来新消息时，**菜单栏托盘图标和 Dock 图标同时**显示“有消息”样式：托盘图标显示红点，Dock 图标右上角显示红色角标（能拿到数字就显示数字，否则显示红点）。用户打开或激活该应用后自动消失。
3. Dock 可以从各种入口添加和固定应用，可以拖动排序、拖出移除，全部持久化。
4. Dock 右键菜单的上半部分是应用自己的跳转列表（分类、任务、固定项），下半部分是 macOS 风格的选项、窗口列表和退出。

### 2.2 非目标

- **不做通知横幅和通知中心**，也不读取 Windows toast 通知（`UserNotificationListener` 需要包身份，用户已确认不需要）。
- 不注入 explorer.exe 或任何第三方进程，不 hook 其他进程的 API（PRD §0.2）。
- 不读取微信等应用的私有数据库或内存，也不逆向它们的协议来拿未读数。
- 跳转列表里**不提供**“从列表中删除 / 在列表中固定”等**写操作**（v1 只读 + 执行）。如果以后要做，单独评估。
- Dock 不做“文档堆栈 / 文件夹堆栈”（PRD A8 已排除）。

---

## 3. 功能 F1：菜单栏托盘图标自由排序 + 拖入折叠区隐藏

### 3.1 用户故事

- 作为用户，我想把常用的托盘图标（微信、加速器）拖到最右边，不常用的排在左边。
- 作为用户，我想把不想看到的图标（显卡驱动、更新器）拖进折叠箭头 `›` 里，平时不占菜单栏；需要时点开箭头还能用。
- 作为用户，我想把折叠区里的图标拖回菜单栏，让它重新常驻。
- 作为用户，我重启电脑后，顺序和隐藏状态都应该保持。

### 3.2 交互细节（决定版）

**拖动手势：推荐“直接拖动 + 阈值”，同时支持 Alt+拖动**

- 直接拖动：左键按下后，指针移动超过 **6 dp**（与 Dock 的 `k_drag_threshold_dp` 一致），或者按住不动超过 **350 ms** 后再移动超过 3 dp，就进入拖动。
  - 进入拖动后，**这一次按下和抬起都不再发给应用**。
- Alt+拖动：按住 Alt 时，左键按下立即进入“可拖动”状态，阈值降为 2 dp，并且不会给应用发任何点击。对应 macOS 的 ⌘+拖动，Win 键留给系统。
- **为什么不只用 Alt+拖动**：用户原话是“用户可以自由更改顺序”，大多数人不知道修饰键；Windows 11 自己的托盘也支持直接拖。
- **保证点击不受影响**：改 `as_tray_host_mouse`（`tray_host.c:528`）：
  - `WM_LBUTTONDOWN` 时**只记录**（serial、时间、坐标），不发送。
  - `WM_LBUTTONUP` 时，如果没进入拖动，就依次补发 `WM_LBUTTONDOWN → WM_LBUTTONUP → NIN_SELECT`（v≥3）。
  - 双击判定改成“上一次**完成的单击**时间与位置”，满足条件时补发 `WM_LBUTTONDBLCLK`，不再补发 NIN_SELECT，与现有逻辑等价。
  - 补发的消息中间间隔 0 ms 即可（同一个线程连续 `PostMessage`/`SendNotifyMessage`，按现有 `send_callback` 的方式）。
  - 右键（`WM_RBUTTONDOWN/UP`、`WM_CONTEXTMENU`）**不延迟**，保持原样。
  - 鼠标中键不参与拖动。
- **代价**：按下要等到松手才送达应用，单击反馈最多延迟一次点击的时长（通常不到 150 ms）。Windows 11 的托盘本身也这样处理，可以接受。验收里专门检查。

**拖动中的视觉**

- 被拖的图标跟随指针（只能水平移动，限制在托盘区和折叠箭头之间），透明度 0.6。其他图标以 150 ms 的缓动让出空位，与 Dock 的动画曲线一致。
- 拖到折叠箭头上：箭头高亮，并显示一个提示 pill，文字“隐藏到折叠区”。
  - 停留 **400 ms** 后自动展开折叠弹出层（spring-loaded），这时可以把图标拖进弹出层，在里面选位置。
- 在折叠弹出层里按下并拖动：
  - 拖出弹出层边界、进入菜单栏托盘区，就变成“显示”，插入位置跟随指针。
  - 在弹出层内拖动，就是调整折叠区内部的顺序。
- 用户原话“拖到另外一个图标下面”：把图标**向下拖出菜单栏**超过 **24 dp**，松手也视为“隐藏到折叠区”。这时显示与 Dock 拖出移除同风格的“隐藏”标签。
- Esc 或拖动中按右键：取消拖动，图标弹回原位。
- 拖动开始时，关闭托盘 tooltip 和 hover 定时器（`end_hover`），并给正在 hover 的图标补发 `NIN_POPUPCLOSE`。

**折叠箭头的显示规则（与现在不同）**

- 折叠区 = 用户手动隐藏的图标 ∪ 宽度放不下的图标。
- 只要折叠区不为空就显示箭头；为空就不显示。
- 宽度不够时，**从“顺序最靠左”的可见图标开始挤进折叠区**（macOS 行为），但不改变它的 `hidden` 设置。之后宽度够了会自动回到菜单栏。

**其他入口**

- 设置 → 菜单栏 → “菜单栏图标”列表：
  - 每行显示图标、名称（tip 的第一行，或 exe 名）、开关“在菜单栏显示”。
  - 支持拖动排序（可选；至少提供 ↑↓ 按钮）。
  - 一个“重置为默认顺序”按钮。
  - 图标当前不在运行时，显示为灰色“未运行”，但条目保留。
- 托盘图标上 **Alt+右键**：弹出 AquaShell 自己的小菜单，只有两项：“隐藏到折叠区 / 在菜单栏显示”和“菜单栏图标设置…”。不带 Alt 的右键仍然发给应用。

### 3.3 数据模型

**稳定键（`tray key`）**：hWnd 每次运行都会变，所以不能用它。

```
key = lower(exe_basename) + "|" + ( has_guid ? "g:" + GUID字符串(大写,带花括号) : "u:" + uID十进制 )
例： "weixin.exe|u:1"、"securityhealthsystray.exe|g:{7820AE78-23E3-4229-82C1-E41CB67D5B9C}"
```

- 为什么用 exe 文件名而不是完整路径：有些应用的安装目录带版本号，例如 `Discord\app-1.0.9xxx\Discord.exe`，升级后完整路径就变了。完整路径另外存在 `path` 字段里，只用于显示和消歧。
- 同一个 exe、同一个 uID 出现在多个进程里（极少）时，按添加顺序加后缀 `#2`。
- `AsTrayIcon.exe[64]` 改成存完整路径 `exe_path[AS_PATH_CAP]`，再加一个 `key[160]`，在 NIM_ADD 时计算一次。

**配置（`menuBar` 下新增）**：

```jsonc
"menuBar": {
  "trayIcons": true,
  "trayLayout": [                      // 视觉顺序：从左到右
    { "key": "nvcontainer.exe|u:0", "name": "NVIDIA", "path": "C:\\...\\NVDisplay.Container.exe", "hidden": true,  "lastSeen": "2026-11-30" },
    { "key": "tailscale-ipn.exe|u:0", "name": "Tailscale", "path": "...", "hidden": false, "lastSeen": "2026-11-30" },
    { "key": "weixin.exe|u:1",      "name": "微信",      "path": "...", "hidden": false, "lastSeen": "2026-11-30" }
  ],
  "trayNewIconPlacement": "visibleLeft",   // "visibleLeft" | "hidden"：新出现图标的默认去向
  "trayAttentionStyle": "dot"              // 见 F2："dot" | "passthrough" | "both" | "off"
}
```

- 合并规则：做成纯函数，必须写单测。
  - 运行中图标按 `trayLayout` 里的顺序排列。
  - 不在 `trayLayout` 里的新图标，按 `trayNewIconPlacement` 插入（默认插到可见区最左边，和 macOS 新菜单栏项出现在左侧一致），并写回配置。
  - 在 `trayLayout` 里但当前没运行的条目保留，只是不显示。
  - 条目数上限 128；超过时删掉 `lastSeen` 最旧且未运行的条目。
- 写配置走 `as_config_store_begin_edit / commit_edit`（有防抖）。拖动结束时提交一次，**拖动过程中不要写盘**。
- `config.c` 的未知字段保留机制（`extra_root_fields`）只覆盖顶层字段，所以 `trayLayout` 必须正式加进 `AsMenuBarConfig` 并实现解析和写出。

### 3.4 技术设计

- `tray_host.c`：
  - 新增 `as_tray_host_apply_layout(const AsTrayLayout *layout)`。它生成两个索引表 `g_order_visible[]` 和 `g_order_overflow[]`。`as_tray_host_visible_count/visible_icon/bitmap/set_icon_rect/mouse` 全部改成经过这两张表间接寻址。
  - 对外 API 改成区分“菜单栏区”和“折叠区”，例如 `as_tray_host_bar_count()`、`as_tray_host_overflow_count()`，或者加一个参数 `AsTrayZone zone`。
  - 新增 `as_tray_host_key(index)`，返回稳定键。
- `menubar_view.c` 的 `layout_tray_icons`（:220）：
  - 不再自己决定谁进折叠区，只按 bar 区的列表从右往左摆，放不下的再交给溢出处理。
  - 拖动中渲染：跟随指针的图标单独画在一个 visual 上，其他 slot 加 x 方向偏移。
- `tray_overflow.c`：
  - `pop_proc` 加上拖动状态机（复用同一套阈值逻辑）。
  - 弹出层要接受“从菜单栏拖进来”的指针，所以拖动期间要 capture（`SetCapture` 在菜单栏窗口上）。命中弹出层时，由菜单栏窗口把坐标换算后交给弹出层的 `as_tray_overflow_drag_over(pt)` 和 `as_tray_overflow_drop(pt)`。
- 拖动状态机放在新文件 `src/ui/tray_drag.c/.h`，做成纯逻辑：输入是指针事件和各区域矩形，输出是插入位置和目标区。这样便于单测。
- 设置面板：`page_menubar` `settings_panel.c:926` 加一个列表控件。如果现有 UI 控件不够，先用“开关 + ↑↓ 按钮”的行列表。

### 3.5 边界情况

- 拖动中被拖的应用退出（NIM_DELETE）：立刻取消拖动，不写配置。
- 拖动中有其他图标新增或删除：保持当前插入位置，按 key 重新计算。
- 有图标**主动隐藏自己**（`NIS_HIDDEN`）：它不出现在任何区，但 `trayLayout` 里的条目保留。
- 多显示器或菜单栏在其他屏幕：所有坐标都用物理像素，按 PRD §14 #7 处理。
- Explorer 重启后，应用会重新 NIM_ADD，key 不变，顺序也不变。
- `trayIcons=false`：所有拖动功能不可用。设置页列表置灰，并提示“需先开启‘显示后台应用图标’”。
- 全屏应用时菜单栏隐藏，拖动不可能发生，无需处理。

### 3.6 验收标准

| ID | 标准 |
| --- | --- |
| F1-AC1 | 单击、双击、右键微信 / Tailscale / Logitech G HUB 的托盘图标，行为与改动前一致（打开主窗口 / 弹出菜单）。单击从松手到应用收到 `WM_LBUTTONUP` 的延迟 ≤ 50 ms，日志里打印时间戳 |
| F1-AC2 | 在菜单栏上拖动一个图标，跨过两个位置松手，顺序立即改变。`config.json` 的 `trayLayout` 顺序与视觉一致，从左到右 |
| F1-AC3 | 把图标拖到折叠箭头上，400 ms 后弹出层展开；松手后图标进入弹出层，菜单栏上消失，`hidden=true` |
| F1-AC4 | 从弹出层把图标拖回菜单栏，它显示在松手位置，`hidden=false` |
| F1-AC5 | 把图标向下拖出菜单栏超过 24 dp 后松手，图标被隐藏到折叠区 |
| F1-AC6 | 退出并重启 AquaShell，再结束并重开 explorer.exe，顺序和隐藏状态不变 |
| F1-AC7 | 被测应用完全退出再启动（hWnd 和 pid 都变了），仍然回到原来的位置和隐藏状态 |
| F1-AC8 | 拖动过程中按 Esc，图标回到原位，配置不变；拖动过程中没有任何点击消息发给应用（用测试托盘程序记录收到的消息来验证） |
| F1-AC9 | Alt+拖动可以直接拖，不会触发应用的单击 |
| F1-AC10 | 不回归：Dock 点击穿透、隐藏任务栏、最大化窗口不盖住菜单栏和 Dock（工作区 top = 菜单栏高度，bottom = Dock 顶）、托盘 Z 序守卫，全部仍然正常 |

### 3.7 测试

- 单测（`tests/`）：key 生成；`trayLayout` 合并（新增 / 缺失 / 超限裁剪）；拖动状态机（阈值、插入位置、目标区判定）；“延迟按下”的点击合成序列（单击 / 双击 / 拖动 / 取消）。
- 手测程序：`tests/tools/tray_probe.c`（或 PowerShell + C# Add-Type）。它注册两个托盘图标（v4 和 v0 各一个），把收到的每条回调消息带时间戳写进日志。用它检查 F1-AC1 和 F1-AC8。

---

## 4. 功能 F2：统一新消息提示（同一套信号同时驱动托盘图标和 Dock 图标）

### 4.1 用户故事

- 作为用户，微信来新消息时，我希望菜单栏上的微信图标出现红点，**Dock 上的微信图标也出现红色角标**，不管微信窗口是不是被我最小化或关掉了。
- 作为用户，Telegram、Outlook 这类能提供未读数的应用，我希望 Dock 角标直接显示数字，就像 macOS。
- 作为用户，我把微信图标藏进了折叠区，也不想漏掉消息：折叠箭头上要有提示。
- 作为用户，我打开微信看完消息后，托盘和 Dock 上的提示都应该自动消失。

### 4.2 先说实话：Windows 上“有新消息”是怎么表达的

Windows 没有统一的“未读数”API。各应用表达的方式不同：

| 信号 | 谁在用（举例） | AquaShell 能否拿到 | 能否拿到数字 |
| --- | --- | --- | --- |
| **托盘图标闪烁**：应用定时用 `NIM_MODIFY` 在“正常图标”和“空白或高亮图标”之间切换，周期约 300–600 ms | **微信 / Weixin**、QQ、钉钉、企业微信等国内 IM 的典型做法 | ✅ 托盘消息本来就先经过我们（`handle_notify_copydata`） | ❌ 拿不到 |
| **任务栏按钮闪烁**：`FlashWindowEx` | 很多 IM、下载工具、需要用户注意的对话框 | ✅ 用 `RegisterShellHookWindow` 接收 `HSHELL_FLASH`（0x8006）。只需要一个普通窗口，不用注入，Cairo / ManagedShell 就是这么做的 | ❌ 拿不到 |
| **任务栏角标图标**：`ITaskbarList3::SetOverlayIcon(hwnd, hIcon, desc)` | Telegram、Teams、Outlook、Slack、Discord 等 | ✅ 前提是我们的 `Shell_TrayWnd` 带 `"TaskbandHWND"` 属性，指向我们的 relay 窗口（ManagedShell 做法，见 4.6）。消息是 `WM_USER+79`（wParam=hwnd，lParam=HICON）和 `WM_USER+85`（描述文字，在共享内存里，要用 `SHLockShared(handle, 发送方pid)` 读） | ⚠️ 部分：描述文字里常有数字，比如 “3 unread messages”，可以用正则提取；图标本身是画出来的数字，**不做 OCR** |
| **窗口标题里的数字**，例如 “(3) Inbox”、“微信(3)” | 网页类应用、部分 Electron 应用 | ✅ 现有窗口跟踪已经有标题（`as_apps_get_window_title`） | ✅ 正则提取 |
| UWP 磁贴角标（`BadgeNotification`） | 少数商店应用 | ❌ 没有受支持的读取方式 | — |

**微信的具体情况**：新消息时微信会让托盘图标闪烁，也可能闪烁任务栏按钮。它**不提供**未读数，标题一般就是“微信”。所以微信**只能显示红点，不显示数字**。版本不同表现可能不一样，实施时必须用真实消息验证：让用户的另一台设备给自己发一条消息，记录 `icon_gen` 变化频率和 `HSHELL_FLASH`。

### 4.3 应用匹配：托盘图标 ↔ Dock 项 ↔ 窗口

所有信号先归到一个**应用键 `app_key`**，托盘图标和 Dock 项用同一个 `app_key` 取提示状态。这样任何来源的信号都会同时出现在两个地方。

**`app_key` 的计算**（与 Dock 现有的分组规则保持一致，`window_scan.c` 里 `as_apps_refresh_dock_items` 用的那套）：

1. 有 AUMID 时：`"aumid:" + lower(AUMID)`。AUMID 的取法见 6.3 的 1–3 步：窗口属性 → 打包进程 → 快捷方式。
2. 否则：`"exe:" + lower(exe 完整路径)`。

**各信号怎么得到 `app_key`**：

| 信号来源 | 已知信息 | 推导 |
| --- | --- | --- |
| 托盘图标 | `AsTrayIcon.pid`、`owner` 窗口（通常是隐藏窗口） | ① `owner` 窗口如果有 AUMID 属性就用它；② 否则用 `pid` 查询，打包进程用 `GetApplicationUserModelId`；③ 否则用 `QueryFullProcessImageNameW(pid)` 得到 exe 路径。结果缓存在 `AsTrayIcon.app_key`，在 NIM_ADD 时算一次 |
| `HSHELL_FLASH` / 标题 / 角标图标 | 顶层窗口 hwnd | 复用 `window_scan.c` 已有的窗口 → AUMID 缓存（`g_wnd_aumid_cache` :102）和窗口 → exe 路径 |
| Dock 项 | `AsDockItem.aumid / exe_path / key` | 直接按上面的规则算 |

**匹配兜底（必须实现，否则微信会对不上）**：

- 同一个应用经常有多个进程，比如托盘图标属于辅助进程、窗口属于主进程，或者 Chrome/Electron 的多进程。所以 AUMID 和完整路径都对不上时，再按 **exe 文件名 + 安装目录前缀**匹配：两个 exe 在同一个“应用根目录”（`Program Files\<厂商>\<产品>` 或 `%LOCALAPPDATA%\<产品>` 的前两级）下，就视为同一应用。
- 允许在配置里手动写映射：`dock.badgeAliases: { "weixinhelper.exe": "weixin.exe" }`。
- Dock 上的**固定项**即使应用没有窗口（例如微信只剩托盘），也要能显示角标：固定项的 `target` 解析出 exe 路径或 AUMID，与托盘图标的 `app_key` 匹配。**这是用户最主要的场景**：微信关掉窗口只留托盘，Dock 上固定的微信图标照样要出角标。
- 应用既没固定在 Dock、也没有窗口（只有托盘图标）时，Dock 上本来就没有它，只在托盘上显示红点。

把以上规则做成纯函数 `as_attention_match(const AsAppIdentity *a, const AsAppIdentity *b)`，必须写单测。

### 4.4 用户可见行为（决定版）

**托盘图标**（菜单栏或折叠区里），按 `menuBar.trayAttentionStyle`：

- `"dot"`（默认，macOS 风格）：**不闪**，固定显示应用的“正常帧”图标，右上角加一个红点（直径 6 dp，与菜单栏背景同色描边 1 dp）。
- `"passthrough"`：原样闪烁，和 Windows 一样，不加红点（但 Dock 角标照常）。
- `"both"`：闪烁 + 红点。
- `"off"`：托盘上不显示任何提示（Dock 角标由 `dock.badges` 单独控制）。
- 有提示的图标在折叠区里时，**折叠箭头也显示红点**。
- 托盘图标的数字：托盘空间太小，**只显示红点不显示数字**，与 macOS 菜单栏一致。数字只在 Dock 上显示。

**Dock 图标**，按 `dock.badges` 和 `dock.badgeStyle`：

- 有数字时：图标右上角显示红色胶囊（`#FF3B30`，白色粗体数字，高 = 图标尺寸 × 0.36，最小 18 dp，左右内边距 5 dp，超过 99 显示 “99+”），带 1 dp 的浅色描边，macOS 风格。角标中心大约在图标右上角往内 12% 处，部分超出图标边缘。
- 只有提示没有数字时：同位置显示红点（图标尺寸 × 0.22，最小 10 dp）。
- `badgeStyle: "dotOnly"` 时，即使有数字也只显示红点。
- 角标跟随悬停放大一起缩放，位置相对图标固定。拖动该图标时角标跟着走，透明度一致。
- **第一次出现提示时跳动**（可选，`dock.badgeBounce`）：
  - `"once"`（默认）：从无提示变成有提示时，Dock 图标跳动 **1 次**（复用 `as_dock_view_start_bounce`，振幅和启动跳动一样，时长约 0.6 s）。
  - `"untilActive"`：一直跳，直到用户激活该应用（macOS 对“需要注意”的应用就是这样）。为避免烦人，最多跳 10 s。
  - `"off"`：不跳。
  - Dock 自动隐藏时：有新提示**不自动弹出 Dock**（避免打扰）；Dock 下次显示时角标已经在了。
  - 全屏应用时（`fullscreen.c` 判断）不跳动。
- 托盘和 Dock 的数字、红点来自**同一份状态**，任何时刻两边一致：托盘有红点 ⇔ Dock 上该应用（如果在 Dock 上）有角标。只有一个例外：用户把某种样式设成 `off`。

**清除规则**（对托盘和 Dock 同时生效）：

| 来源 | 清除条件 |
| --- | --- |
| 托盘闪烁 | 闪烁停止，并且图标回到正常帧 ≥ 1.5 s |
| 任务栏闪烁（`HSHELL_FLASH`） | 该应用**任意窗口成为前台**（`HSHELL_WINDOWACTIVATED / HSHELL_RUDEAPPACTIVATED`，或现有的前台跟踪） |
| 角标图标 | 应用调用 `SetOverlayIcon(hwnd, NULL)`，或该窗口被销毁 |
| 标题数字 | 标题里不再有数字，或该窗口被销毁 |
| 全部 | 应用所有进程都退出：清除该 `app_key` 的所有状态 |

- **激活应用会清除“没有数字的提示”**：用户通过 Dock 点击、Alt-Tab 或托盘单击，让该应用的任意窗口成为前台，就清除 FLASH 来源；同时把托盘闪烁来源标记为“已看过”，在闪烁真正停止前不再显示。理由：微信在窗口前台时通常会自己停止闪烁，但有的版本会延迟几秒，用户看着提示还亮着会觉得没清掉。
- **有数字的来源（角标图标、标题）不被激活清除**，以应用自己报告的数字为准；数字变成 0 或消失才清除。这和 macOS 一致：打开邮件不会清角标，读完才清。
- 用户点击托盘图标但应用**没有**弹出窗口（只弹了菜单）：不清除。

### 4.5 数据结构与模块

新增模块 `src/apps/attention.c/.h`（“注意力服务”，只处理逻辑，不画东西）：

```c
typedef enum { AS_ATT_SRC_TRAY = 1, AS_ATT_SRC_FLASH = 2, AS_ATT_SRC_OVERLAY = 4, AS_ATT_SRC_TITLE = 8 } AsAttentionSource;
typedef struct {
    wchar_t aumid[160];             /* 可为空 */
    wchar_t exe_path[AS_PATH_CAP];  /* 小写完整路径，可为空 */
    DWORD pid;                      /* 0 = 未知 */
} AsAppIdentity;
typedef struct {
    wchar_t app_key[AS_PATH_CAP + 8];
    UINT sources;                   /* AsAttentionSource 位或，已按 badgeSources 过滤 */
    int count;                      /* -1 = 只有红点，没有数字 */
    BOOL tray_seen;                 /* 激活后托盘闪烁已看过 */
    ULONGLONG since_ms;             /* 从无到有的时间，用于触发跳动 */
    UINT generation;                /* 每次变化 +1，用于 UI 判断是否需要重画 */
} AsAttentionState;

BOOL as_attention_match(const AsAppIdentity *a, const AsAppIdentity *b);           /* 纯函数 */
void as_attention_on_tray_icon_changed(const AsTrayIcon *e, UINT icon_hash, BOOL blank, ULONGLONG now);
void as_attention_on_tray_icon_removed(const AsTrayIcon *e);
void as_attention_on_shell_flash(HWND hwnd, ULONGLONG now);
void as_attention_on_foreground(HWND hwnd);
void as_attention_on_overlay(HWND hwnd, HICON icon /*NULL=清除*/, const wchar_t *desc);
void as_attention_on_title(HWND hwnd, const wchar_t *title);
void as_attention_on_window_destroyed(HWND hwnd);
BOOL as_attention_get_for_identity(const AsAppIdentity *id, AsAttentionState *out); /* Dock 与托盘都用它 */
BOOL as_attention_tray_flashing(DWORD tray_serial, HICON *out_steady_icon);
void as_attention_tick(ULONGLONG now);   /* 每 250 ms 一次，处理超时清除 */
/* 状态变化时 PostMessage(g_menu, k_msg_attention_changed, 0, 0)，托盘和 Dock 都在这个消息里刷新 */
```

- 状态表上限 64 个应用；按 `app_key` 查找。
- 线程：全部在 UI 线程。WinEvent / shell hook 回调里只投递消息（PRD §14 #8）。

### 4.6 信号采集的技术设计

- **托盘闪烁检测**（纯函数状态机，要单测）：
  - 在 `apply_fields`（`tray_host.c:322`）每次 `NIF_ICON` 时，计算图标内容哈希：`GetIconInfo` 取位图后降采样到 32×32，再算 FNV-1a。如果整张图几乎全透明，标记为 `blank`。
  - 进入提示状态：2.5 s 内图标变化 ≥ 3 次，并且出现过 ≥ 2 种不同哈希（其中一种可以是 blank）。
  - “正常帧”= 进入闪烁前最后一个稳定（≥ 3 s 没变过）的图标；如果没有，就取闪烁中出现次数最多的非 blank 帧。
  - 退出提示状态：连续 1.5 s 没有变化，并且当前帧 = 正常帧。
  - **动态图标防误判**：一些应用会用图标显示状态，比如 memreduct 每秒改一次托盘图标上的数字。规则：最近 10 s 内出现 > 4 种不同哈希且没有 blank，就判定为“动态图标”，不算提示。另外支持按托盘 key 的忽略列表 `menuBar.trayAttentionIgnore`。
  - `"dot"` 模式的渲染：`as_tray_host_bitmap`（`tray_host.c:839`）在提示状态时返回“正常帧”的位图，而不是当前帧。注意 `bmp_gen` 缓存要把“正常帧 / 当前帧”区分开。
- **HSHELL_FLASH**：
  - 在 `shell_host.c` 用 `g_menu`（或新建一个隐藏窗口）调用 `RegisterShellHookWindow`，`RegisterWindowMessage(L"SHELLHOOK")`。
  - 处理 `HSHELL_FLASH`（0x8006）以及 `HSHELL_WINDOWACTIVATED`、`HSHELL_RUDEAPPACTIVATED`（0x8004，用来清除）。
  - **不要**调用 `SetTaskmanWindow`。退出时 `DeregisterShellHookWindow`。
- **ITaskbarList 中继**（同时修复第 0 节提到的回归）：
  - 新建 relay 窗口 `AquaShell.TaskbandRelay`（普通的隐藏顶层窗口，`WS_EX_TOOLWINDOW`，不出现在 Alt-Tab 里）。
  - `as_tray_host_start`（`tray_host.c:716`）时：`SetPropW(g_tray, L"TaskbandHWND", relay_hwnd)`，同时记下 Explorer 那个 `Shell_TrayWnd` 上原来的 `TaskbandHWND`（指向 Explorer 的 `MSTaskSwWClass`）。
  - relay 窗口收到 `WM_USER+50..+90` 时：先记录对我们有用的消息，再**原样转发**给 Explorer 的 taskband，保证任务栏重新显示或 AquaShell 退出后状态没丢。
    - 有用的：+79 角标图标，+85 角标描述。+64 和 +65 是进度条，先只记录，以后可以在 Dock 图标下画进度条。
    - 转发描述消息时，lParam 是发送方进程的共享内存句柄，**不能直接转发**。要先 `SHLockShared` 读出字符串，再用 `SHAllocShared(..., explorer_pid)` 重新打包。不确定的消息号一律原样 `SendMessageTimeout` 转发，超时 200 ms。
  - 消息号对照（来自 ManagedShell `TasksService.cs` 的注释）：+50 ActivateTab、+60 MarkFullscreenWindow、+64 SetProgressValue、+65 SetProgressState、+79 SetOverlayIcon（icon）、+85 SetOverlayIcon（description）、+87 SetTabProperties。其余号码**先只记录日志并转发**，在 Win11 24H2/25H2 上实测后再确定含义。
  - 收到的 HICON 归应用所有：**立即 `CopyIcon`**，自己负责释放（PRD §14 #9）。
  - `as_tray_host_stop` 时 `RemovePropW`，然后广播 `TaskbarCreated`，让应用重新向 Explorer 注册（现有逻辑已经会广播）。
  - 应用要先收到 `TaskbarButtonCreated` 才会调用 ITaskbarList3。这个消息是 Explorer 发的，**不受影响**；但要验证中继之后应用不会因为返回值不同而停止调用。
- **标题数字**：
  - 正则只匹配**标题开头或结尾**的 `(\d+)`、`（\d+）`、`[\d+]`，防止误把版本号或日期当成数字。
  - 默认只对白名单应用启用（浏览器 PWA、Outlook、Teams 经典版、Thunderbird），可以在配置里加。
  - 标题变化来自现有窗口跟踪（`EVENT_OBJECT_NAMECHANGE` 已经在跟踪器里，或者在 80 ms 防抖刷新时比对）。
- **数字合并**：同一应用的多个来源或多个窗口同时有数字时，取最大值，不累加（避免同一个未读数被两个来源重复计算）。

### 4.7 渲染接入

- **托盘**：`menubar_view.c` 的 `layout_tray_icons`（:220）给每个托盘 visual 叠加一个红点 visual，用 `as_attention_get_for_identity` 判断。折叠箭头和 `tray_overflow.c` 的 `pop_paint`（:227）同理。
- **Dock**：
  - `window_scan.h` 的 `AsDockItem` 加 `int badge_count; BOOL badge_dot; UINT badge_gen;`，在 `as_apps_refresh_dock_items` 里填充。没有窗口的固定项也要按 4.3 匹配。
  - 角标变化时返回 `AS_DOCK_INDICATORS_CHANGED`，走 `as_dock_view_refresh_indicators`，**只重画指示层**，不能触发整条 Dock 重新布局，也不能改变 `sync_input_region`（`dock_view.c:345`）的命中区。
  - `dock_view.c` 在画运行点的地方附近为每个图标加一个角标 visual：文字用 DirectWrite，跟随放大的 transform。物理像素对齐（PRD §14 #7）。
  - 跳动：`k_msg_attention_changed` 处理时，对 `since_ms` 是新的（从无到有）应用调用 `as_dock_view_start_bounce(key)`；`untilActive` 模式下在激活或 10 s 后调用 `as_dock_view_stop_bounce`。
- 无障碍：Dock 图标的 tooltip 或无障碍名称追加“，3 条新消息”或“，有新消息”。

### 4.8 边界情况

- 微信窗口当前在前台时，它一般不闪烁，也就不显示提示，这是正确的。
- AquaShell 启动时应用已经在闪烁：托盘会在下一次 NIM_MODIFY 时被检测到；`FlashWindowEx` 的状态无法回溯，可以接受。
- 应用在 Dock 上有多个图标（例如 Chrome 的两个配置文件，AUMID 不同）：按各自的 AUMID 分别显示。
- 托盘图标和 Dock 项匹配失败：托盘照常显示，Dock 不显示；日志记录一次“attention: no dock match for <exe 名>”，便于加别名。
- Explorer 的托盘图标被过滤（`is_visible_entry` 里 callback 为 0 的那些），不参与提示。
- 关闭 `trayIcons` 后，托盘来源全部失效（我们收不到托盘消息），其他来源照常驱动 Dock 角标。
- **AquaShell 崩溃**：`TaskbandHWND` 属性随窗口一起销毁。要验证 AquaShell 被 kill 之后，ITaskbarList 调用会回落到 Explorer（watchdog 会广播 `TaskbarCreated`）。
- Dock 自动隐藏且收起时：角标状态照常更新，不弹出 Dock，也不跳动。

### 4.9 验收标准

| ID | 标准 |
| --- | --- |
| F2-AC1 | 用测试程序 `tray_blinker`（托盘图标每 500 ms 交替两种图标，它也有一个窗口并且固定在 Dock 上），≤ 2 s 内**托盘图标出现红点**（dot 模式下不再闪烁），**同时 Dock 上它的图标右上角出现红点角标** |
| F2-AC2 | `tray_blinker` 停止交替 1.5 s 后，托盘红点和 Dock 角标**同时**消失 |
| F2-AC3 | 关掉 `tray_blinker` 的窗口（只留托盘图标），它在 Dock 上的**固定项**仍然显示角标 |
| F2-AC4 | 用测试程序调用 `FlashWindowEx(FLASHW_ALL\|FLASHW_TIMERNOFG)`，对应 Dock 图标 ≤ 500 ms 出现红点角标，如果它有托盘图标，托盘也出现红点；激活该窗口后两处都消失 |
| F2-AC5 | 用测试程序调用 `ITaskbarList3::SetOverlayIcon(hwnd, icon, L"3 unread")`，Dock 显示数字 **3**，托盘（如有）显示红点；改成 `L"12 unread"` 后显示 12；传 `L"120 unread"` 显示 “99+”；`SetOverlayIcon(hwnd, NULL, NULL)` 之后两处都消失。激活窗口**不会**清除数字 |
| F2-AC6 | 标题从 “Test” 改成 “(5) Test”，Dock 显示 5；改回后消失。标题 “Tool v2.3 (2026)” 这类**不**显示角标 |
| F2-AC7 | `dock.badgeBounce="once"` 时，提示从无到有，Dock 图标跳动且只跳 1 次；已有提示时数字变化不再跳；`"off"` 时不跳；全屏应用时不跳 |
| F2-AC8 | memreduct 这类每秒更新数字图标的程序，30 分钟内托盘和 Dock **都不出现**提示 |
| F2-AC9 | 在菜单栏托盘开启的情况下，把 Windows 任务栏临时显示出来（关掉“隐藏任务栏”），F2-AC5 的角标和进度条在 Explorer 任务栏上**也能看到**，证明中继转发正确 |
| F2-AC10 | 真实微信：用另一台设备给本账号发一条消息，菜单栏微信图标出现红点（如果微信被藏进折叠区，折叠箭头也有红点），**Dock 上的微信出现红点角标**；打开微信看完消息后两处都消失。在验收报告里记录观察到的信号来源（托盘闪烁 / FLASH） |
| F2-AC11 | 切换 `trayAttentionStyle` 的四种值、`dock.badges` 开关、`dock.badgeStyle`，行为都符合 4.4；托盘和 Dock 的开关互不影响 |
| F2-AC12 | 角标出现、变化和消失时 Dock 不抖动、不重新布局，`sync_input_region` 的命中区不变（点击穿透仍然正确）；悬停放大时角标跟随缩放且位置正确 |

### 4.10 测试

- 单测：`as_attention_match`（AUMID 相同、路径相同、同目录不同 exe、别名、完全不同）；闪烁检测状态机（交替两帧、交替 blank、动态数字图标、单次更新）；数字提取（中英文括号、“3 unread”、“3 条未读”、99+、误报样例 “v2.3”“2026”）；清除规则（激活清 FLASH 不清数字、窗口销毁、进程退出）；跳动触发（只在从无到有时）。
- 测试程序（`tests/tools/`）：`tray_blinker`（托盘交替图标 + 一个普通窗口，可以开关闪烁）、`flash_probe`（`FlashWindowEx`）、`overlay_probe`（`SetOverlayIcon` 带描述文字、`SetProgressValue`）、`title_probe`（改自己的窗口标题）。
- 手测：F2-AC10 需要用户配合发一条真实微信消息；其余都用测试程序，不碰用户应用。

---

## 5. 功能 F3：Dock 自由添加 / 固定 / 排序 / 移除

### 5.1 现状对照（已经实现，**不要重写**）

| 能力 | 状态 | 位置 |
| --- | --- | --- |
| 把 `.exe/.lnk` 拖到 Dock 上固定，按插入位置 | ✅ | `dock_drop.c`、`on_dock_files_dropped` `shell_host.c:682` |
| 右键运行中的应用 →“保留在 Dock 中” | ✅ | `k_cmd_pin` `shell_host.c:766` → `pin_running_item_by_key` :659 |
| 拖动排序已固定项 | ✅ | `dock_view.c:864-980`，`as_pins_reorder` |
| 向上拖出约 80 dp → 移除（半透明 +“移除”标签） | ✅ | `k_remove_distance_dp` `dock_view.c:20` |
| 右键 →“从 Dock 中移除” | ✅ | `k_cmd_unpin` |
| 持久化 | ✅ | `dock.pinned[]` |

### 5.2 需要补的部分

1. **启动台**：
   - 右键菜单加“添加到 Dock / 从 Dock 中移除”（`lp_show_context_menu` `launchpad_panel.c:1150`）。用 `as_catalog_*` 生成 `AsPinnedApp`（`app_catalog.c:568` 附近已有从目录项生成 pin 的代码），然后 `as_pins_insert(cfg, &pin, -1)`。
   - 从启动台**把图标拖到 Dock**：启动台在主进程内，不需要 OLE。启动台在拖动时把 pin 规格（`AsPinnedApp`）交给 shell_host，在 Dock 区域松手就插入。Dock 用 `on_dock_drag_over` 已有的插入位置提示。
2. **运行中的未固定图标拖进固定区** = 固定。目前 `dock_view.c:874` 只允许已固定项拖动（`is_pinned` 检查）。改为：未固定项也可以拖；松手位置落在固定区（分隔线左边），就固定到该位置；落在未固定区，就什么也不做，图标弹回。
3. **Spotlight 结果**右键菜单加“添加到 Dock”（如果 Spotlight 已有右键菜单；没有的话，这一项可选）。
4. `as_dock_drop_is_droppable_path`（`dock_drop.c:9`）增加 `.url`（Internet 快捷方式）和 `.appref-ms`（ClickOnce）。UWP 和商店应用通过 AUMID 固定：
   - `kind="aumid"`
   - `target="shell:AppsFolder\<AUMID>"`
   - 启动方式：`ShellExecuteEx` 打开 `shell:AppsFolder\<AUMID>`
5. **固定项与运行窗口的匹配**按 AUMID 优先，exe 路径其次（现有逻辑在 `window_scan.c`，`pin_aumid / resolved_aumid`）。这一点必须保证：否则固定的 Chrome 和运行中的 Chrome 会显示成两个图标，用户会以为固定失败。
6. 达到上限 48 时，拖入或固定要给出明确提示（在 Dock 上方显示一个提示 pill），不能静默失败（PRD §0.2）。

### 5.3 验收标准

| ID | 标准 |
| --- | --- |
| F3-AC1 | 启动台右键“添加到 Dock”后，Dock 末尾立即出现该应用，`config.json` 写入；重启后还在 |
| F3-AC2 | 从启动台把图标拖到 Dock 两个图标之间，插入到该位置 |
| F3-AC3 | 把运行中的未固定应用图标拖到固定区某个位置，它变成固定项并留在该位置；应用退出后图标仍在 |
| F3-AC4 | 把 `.url` 和 `.appref-ms` 拖进 Dock 能固定并能打开 |
| F3-AC5 | 从启动台固定一个商店应用（例如“计算器”），点击能启动；运行时运行点亮在**同一个**图标上 |
| F3-AC6 | 固定 Chrome 后再打开 Chrome，Dock 上只有一个 Chrome 图标（带运行点） |
| F3-AC7 | 现有拖动排序、拖出移除、右键移除全部不回归 |

---

## 6. 功能 F4：Dock 右键 = 应用自己的跳转列表 + macOS 选项

### 6.1 目标菜单结构（以截图中的 Chrome 为例）

```
┌──────────────────────────────────┐
│ 常去网站                          │  ← 分组标题（灰色、不可点）
│  🌐 Gemini                        │
│  🌐 ChatGPT                       │
│  …                                │
│ 最近关闭的标签页                  │
│  🌐 Google 搜索                   │
│ 任务                              │
│  🟢 打开新的窗口                  │
│  🕶 打开新的无痕窗口              │
├──────────────────────────────────┤
│ ● 窗口标题 1                      │  ← 已有：窗口列表（勾选=前台）
│   窗口标题 2                      │
├──────────────────────────────────┤
│ 选项                          ›   │  ← 子菜单：
│                                   │      ✓ 在 Dock 中保留
│                                   │        登录时打开
│                                   │        在资源管理器中显示
├──────────────────────────────────┤
│ 显示所有窗口 / 打开（已有）        │
│ 退出 / 关闭 N 个窗口（已有）       │
└──────────────────────────────────┘
```

- 截图里 Windows 任务栏原生菜单的对应关系：
  - “Google Chrome”（应用名）→ 用“打开 / 新窗口”代替。
  - “从任务栏取消固定”→ 选项 ›“在 Dock 中保留”取消勾选。
  - “关闭窗口”→ 已有的“退出”项（`WM_CLOSE`，禁止 `TerminateProcess`，见 PRD A7）。
- 跳转列表每个分组最多显示 **10** 项（Windows 默认也是 10）。分组顺序：应用自定义分组 →“已固定”（Pinned）→ 常用 / 最近（Frequent / Recent）→ 任务（Tasks）。与 Windows 任务栏一致：任务放在跳转列表部分的最后。
- 跳转列表为空，或者读取失败、超时（**200 ms**）时，直接不显示这一段，菜单照常弹出。**不允许因为读跳转列表让右键菜单卡住。**

### 6.2 可行性结论（重点）

**Windows 没有“读取其他应用跳转列表”的公开 API。** 公开的 `ICustomDestinationList` 只能**写**自己的列表，`IApplicationDocumentLists` 只能读“自动”的最近 / 常用文件，并且需要 AppID。可选方案：

| 方案 | 做法 | 优点 | 风险 |
| --- | --- | --- | --- |
| **A. 内部 COM 接口（推荐首选）** | 进程内 `CoCreateInstance(CLSID_DestinationList)` 和 `CLSID_AutomaticDestinationList`（`{F0AE1542-F497-484B-A175-A20DB09144BA}`），再 QI 内部接口：<br>• 自定义列表 `IDestinationList`：Win7 `{03F1EED2-8676-430B-ABE1-765C1D8FE147}`、Win10 10240 `{FEBD543D-1F7B-4B38-940B-5933BD2CB21B}`、Win10 10547+ `{507101CD-F6AD-46C8-8E20-EEB9E6BAC47F}`。方法：`SetApplicationID → GetCategoryCount / GetCategory / EnumerateCategoryDestinations`<br>• 自动列表 `IAutomaticDestinationList`：`{BC10DCE3-62F2-4BC6-AF37-DB46ED7873C4}`，以及 10547+ 的 `{E9C5EF8D-FD41-4F72-BA87-EB03BAD5817C}`（`GetList` 多一个 flags 参数）。方法：`Initialize(appid) → GetList(type: 0=已固定, 1=最近, 2=常用)` | 拿到的数据和 Explorer 完全一致：分类名、本地化、图标、固定项；条目直接是 `IShellLink / IShellItem`，可以直接执行。Open-Shell 开始菜单（`Src/StartMenu/StartMenuDLL/JumpLists.cpp`，MIT）多年来一直这样用。**不需要注入**，COM 服务器就在 shell32 / windows.storage 里，进程内加载 | 接口**未公开**，IID 和 vtable 布局可能随 Windows 版本变化。Win11 24H2/25H2 上要**实测**这些 IID 是否还能 QI 成功；失败时必须自动降级到方案 B。vtable 调错会崩溃，所以要先检查 QI 成功，再调用前几个只读方法。整个读取放在**独立 STA 线程**里，加超时，用 SEH 包住（zig cc 下用 `__try` 不现实时，就严格只调已验证的方法） |
| **B. 只读解析磁盘文件（兜底，必须实现）** | `%APPDATA%\Microsoft\Windows\Recent\CustomDestinations\<AppID哈希>.customDestinations-ms`：头部（版本=2，分类数）+ 若干分类（类型 0=自定义分类有名称，1=已知分类 1 常用 / 2 最近，2=任务）+ 每个条目是 CLSID + 序列化的 ShellLink 或 IDList，分类以 `0xBABFFBAB` 结尾。<br>`AutomaticDestinations\<哈希>.automaticDestinations-ms`：OLE 复合文档，用**公开的** `StgOpenStorageEx` 打开，`DestList` 流里有固定标志、访问次数、时间，其余流是 LNK，用 `CLSID_ShellLink` + `IPersistStream::Load` 加载 | 只用公开 API 读文件，格式在 libyal/dtformats、Eric Zimmerman 的 JumpList / JLECmd 里有完整文档；不会崩 | 要算 **AppID 哈希**：大写的 UTF-16 AppID 字符串做 CRC-64，多项式 `0x92C64265D32139A4`，结果写成 16 位小写十六进制。对于隐式 AppID（应用没设置 AUMID），先把 exe 路径按 KNOWNFOLDERID 规范化（例如 `{6D809377-…}\Google\Chrome\Application\chrome.exe`），规范化规则有坑。条目解析、本地化分类名（自定义分类名可能是 `@resource` 字符串，要用 `SHLoadIndirectString`）要自己做。写入和锁冲突：文件可能正在被 Explorer 写，读的时候要用共享读并且能重试 |
| C. 注入 Explorer 或 hook 任务栏 | — | — | **PRD 禁止，不考虑** |

**推荐**：实现 `src/apps/jumplist.c/.h`，对外只暴露一个接口。内部按 **A → B** 的顺序尝试，并把“A 在本机是否可用”的探测结果缓存起来，写进日志。M7 的第一步是做一个 spike：在用户这台 Win11 上用 A 读出 Chrome 的列表，和截图对比。如果 A 不可用，就只用 B 交付，并在报告里写清楚。

### 6.3 AppID（AUMID）解析顺序

对 Dock 项（运行中的窗口优先，其次是固定项）：

1. 窗口属性 `PKEY_AppUserModel_ID`（`SHGetPropertyStoreForWindow`）。Chrome、Edge、Electron 应用通常都会设置。现有代码在 `window_scan.c:30` 附近已经有读取逻辑。
2. 进程级显式 AUMID：打包应用用 `GetApplicationUserModelId(hProcess)`（`window_scan.c:82`）。非打包进程设置的 `SetCurrentProcessExplicitAppUserModelID` 外部读不到，只能靠 1 和 3。
3. 固定项或启动台 `.lnk` 里的 `PKEY_AppUserModel_ID`（`shortcut_reader.c:75`）。
4. 隐式 AppID：exe 完整路径按 KNOWNFOLDER 规范化。用 `SHGetKnownFolderPath` 遍历常用 FOLDERID，例如 ProgramFiles、ProgramFilesX86、System、Windows、LocalAppData、RoamingAppData，替换成 `{GUID}` 前缀。

**校验**：用 B 的哈希算法算出文件名，检查 `CustomDestinations` 或 `AutomaticDestinations` 里有没有对应文件，用来判断 AppID 选对了没有。单测里用本机实际存在的文件反推一个**测试向量**（不要依赖网上的样例哈希，规范化细节因系统而异）。

### 6.4 执行条目

- `IShellItem`（文件、网址）：`SHGetIDListFromObject` → `ShellExecuteEx(SEE_MASK_IDLIST)`。
- `IShellLink`（任务，例如 `chrome.exe --incognito`）：
  - 首选：通过 `IContextMenu` 调用默认动作，`QueryContextMenu(CMF_DEFAULTONLY)` 然后 `InvokeCommand`。这样带上 link 的 AUMID 等属性，Chrome 能识别“从跳转列表启动”。
  - 如果 link 带 `PKEY_AppUserModel_HostEnvironment` 并且是现代应用：改用 `shell:AppsFolder\<AUMID>` 的 `BHID_SFUIObject` 上下文菜单，并传 `PKEY_AppUserModel_ActivationContext` 作为参数（Open-Shell 的 `ExecuteJumpItem` 就这样处理）。
- 所有执行都放到现有的异步 STA 启动器（`as_launcher_open_async`，`dock_actions.h`），**不能阻塞 UI 线程**。
- 执行前调用 `AllowSetForegroundWindow(ASFW_ANY)`，让被启动的窗口能来到前台。

### 6.5 菜单控件需要的增强（`ui/popup_menu.c`）

- `AsMenuEntry` 增加以下字段，并保持旧字段二进制兼容（新增字段默认 0）：
  - `BOOL header;`：分组标题，灰色小字，不可点、不可 hover
  - `HICON icon;` 或 `const AsBitmap *icon;`：每项左侧 16 dp 图标。跳转列表条目的图标通过 `IShellItemImageFactory::GetImage` 取，在后台线程预取
  - `int submenu_id;`：子菜单，悬停 250 ms 或按 → 键展开
  - `wchar_t tooltip[260];`：截断文字的完整内容，例如长网址
- 上限从 40 提到 **80**（跳转列表 3 组 × 10 项 + 窗口列表 16 项 + 固定项 ≈ 60）。
- 菜单项太多时，最大高度 = 当前屏幕工作区高度 - 32 dp，超出部分可以**滚动**（滚轮，或上下箭头悬停区）。
- 子菜单不能被屏幕右边缘或底边截掉；Dock 菜单是向上弹出的，子菜单要向右或向左展开。
- 键盘：↑↓ 移动、→ 展开子菜单、← 返回、Enter 执行、Esc 关闭。

### 6.6 “选项”子菜单

| 项 | 行为 | 实现 |
| --- | --- | --- |
| 在 Dock 中保留（勾选） | 勾选 = 固定，取消 = 取消固定（应用运行中时图标保留到退出） | 复用 `k_cmd_pin` / `k_cmd_unpin` |
| 登录时打开（勾选） | 在**当前用户**的启动文件夹 `shell:startup` 创建或删除一个指向该应用的 `.lnk`（带 AUMID）。如果检测到该应用已经在 `HKCU\...\Run` 或启动文件夹里，就显示为勾选；取消时**只删除我们自己创建的**（`.lnk` 描述字段带标记 `AquaShell`），别人创建的提示用户去“设置 → 应用 → 启动”里关 | 新增 `src/apps/login_items.c`。**不写 HKLM，不需要管理员** |
| 在资源管理器中显示 | 已有 `k_cmd_reveal` | 移进子菜单 |

### 6.7 数据缓存

- 跳转列表**每次右键时读取**（数据会变）：
  - 先用缓存（≤ 30 s）立即弹出菜单。
  - 后台读到新数据，并且菜单仍然打开时，原地刷新。
  - 第一次右键没有缓存时，最多等 200 ms；超时就先弹出不带跳转列表的菜单，读完后插入。
- 不持久化跳转列表内容到配置，也不写进日志。日志只记条目数量和耗时，不记 URL 或文件名，保护隐私。

### 6.8 边界情况

- 只有托盘、没有窗口的应用，以及 AquaShell 内部项（启动台、设置、废纸篓）：不显示跳转列表。
- Explorer（文件资源管理器）的跳转列表包含“固定 / 常用文件夹”，同样支持，打开时走现有的 explorer 特殊处理。
- 同一个应用的多个 AUMID，例如 Chrome 的多个配置文件（`Chrome.ProfileX`）：按窗口实际的 AUMID 读取；固定项按 pin 的 AUMID 读取。
- 条目的目标文件已经不存在：显示为灰色（Windows 也是），点击时提示“项目不可用”。
- 读取线程卡住：超时后放弃该线程的结果（线程自己结束），**不能**泄漏 COM 对象到 UI 线程。

### 6.9 验收标准

| ID | 标准 |
| --- | --- |
| F4-AC1 | 右键 Dock 上的 Chrome，菜单里出现“常去网站 / 最近关闭的标签页 / 任务（打开新的窗口、打开新的无痕窗口）”，内容与 Windows 任务栏原生跳转列表一致（并排截图对比） |
| F4-AC2 | 点“打开新的无痕窗口”会打开 Chrome 无痕窗口；点“常去网站”里的一项，会在 Chrome 里打开对应网址 |
| F4-AC3 | Edge、VS Code（最近打开的文件夹）、Explorer（固定的文件夹）、记事本（最近文件）都能显示各自的跳转列表并能执行 |
| F4-AC4 | 右键到菜单出现：有缓存时 ≤ 80 ms，无缓存时 ≤ 250 ms；跳转列表读取失败时菜单照常出现 |
| F4-AC5 | “选项 › 在 Dock 中保留”的勾选状态正确，切换后立即生效并持久化 |
| F4-AC6 | “选项 › 登录时打开”勾选后，`shell:startup` 里多出一个 `.lnk`；注销再登录后该应用自动启动；取消勾选后 `.lnk` 被删除 |
| F4-AC7 | 菜单项超过屏幕高度时可以滚动；子菜单不出屏幕边界；键盘可以完整操作 |
| F4-AC8 | 日志里有“jumplist: method=A\|B, appid=…, categories=n, items=n, ms=…”，**没有**具体 URL 或文件名 |
| F4-AC9 | 在 A 方法被强制禁用（配置 `dock.jumpListMethod: "files"`）时，B 方法单独也能通过 F4-AC1–3（允许分类名、图标有差异，要在报告里说明） |

---

## 7. 配置文件 schema 汇总（新增字段，全部可选、有默认值）

```jsonc
{
  "menuBar": {
    "trayIcons": true,                       // 已有
    "trayLayout": [ { "key": "", "name": "", "path": "", "hidden": false, "lastSeen": "YYYY-MM-DD" } ],
    "trayNewIconPlacement": "visibleLeft",   // "visibleLeft" | "hidden"
    "trayAttentionStyle": "dot",             // "dot" | "passthrough" | "both" | "off"
    "trayAttentionIgnore": []                // 托盘 key 列表：这些图标的闪烁不算提示
  },
  "dock": {
    "badges": true,                          // Dock 图标显示新消息角标
    "badgeStyle": "auto",                    // "auto"（有数字显示数字，否则红点）| "dotOnly"
    "badgeBounce": "once",                   // "once" | "untilActive" | "off"
    "badgeSources": { "tray": true, "flash": true, "overlay": true, "title": true },
    "badgeTitleApps": ["msedge.exe", "chrome.exe", "outlook.exe", "teams.exe", "thunderbird.exe"],
    "badgeAliases": {},                      // { "辅助进程exe名": "主程序exe名" }，用于托盘 ↔ Dock 匹配
    "jumpLists": true,
    "jumpListMethod": "auto",                // "auto" | "com" | "files"
    "jumpListMaxPerCategory": 10
    // pinned[].kind 新增取值 "aumid"、"url"
  }
}
```

- `badgeSources` 同时作用于托盘和 Dock：关掉某个来源后，它在两处都不再产生提示。
- `AS_CONFIG_SCHEMA_VERSION` 是否升级：新增字段都有默认值，旧配置可以无损读入，**不升级**版本号。但解析器必须对未知值做归一化（`as_config_normalize`）。
- 写配置的单测：解析 → 写出 → 再解析，结果必须相等，覆盖所有新增字段。

---

## 8. 里程碑（建议顺序与工作量）

一次只做一个里程碑。每个里程碑做完后：编译通过（`-Werror`）、跑单测、按验收标准手测、**本地 commit**（不 push），然后停下来汇报。

| 顺序 | 里程碑 | 内容 | 估计 |
| --- | --- | --- | --- |
| M1 | 托盘稳定键 + 持久化 | `exe_path/key` 字段、`trayLayout` 配置读写与合并、按布局排序、手动隐藏进折叠区（先通过设置页开关）、折叠箭头新规则 | 1 天 |
| M2 | 托盘拖拽 | 延迟按下的点击合成、拖动状态机、菜单栏内排序、拖到箭头或弹出层隐藏、拖回显示、Alt+拖动、Alt+右键小菜单 | 2 天 |
| M3 | 注意力服务 + 信号采集 | `attention.c`：`app_key` 与托盘 ↔ Dock 匹配、托盘闪烁检测、`HSHELL_FLASH`、ITaskbarList 中继（`TaskbandHWND`，同时修复第 0 节的回归）、标题数字、清除规则 | 2 天 |
| M4 | 托盘与 Dock 统一提示渲染 | 托盘红点（四种样式）、折叠箭头红点、Dock 红点和数字角标（随放大缩放）、首次提示跳动、设置页开关 | 1.5 天 |
| M5 | Dock 添加补全 | 启动台“添加到 Dock”和拖入 Dock、未固定项拖进固定区、`.url/.appref-ms`、AUMID 固定、上限提示 | 1 天 |
| M6 | 菜单控件增强 | `popup_menu`：分组标题、图标、子菜单、滚动、上限 80、键盘 | 1.5 天 |
| M7 | 跳转列表 | spike（A 方法在本机可用性）→ `jumplist.c`（A+B）→ AppID 解析 → 执行 → Dock 右键整合 →“选项”子菜单（含登录时打开） | 3 天 |

依赖关系：

- M2 依赖 M1。
- M4 依赖 M3。
- M7 依赖 M6。
- M5 独立，可以和 M3/M4 交换顺序。
- **建议先交付 M1–M4**，用户最直观的需求（排序、隐藏、微信在托盘和 Dock 上的新消息提示）就都满足了。

合计约 12 天。

---

## 9. 风险清单

| 风险 | 影响 | 缓解 |
| --- | --- | --- |
| 延迟发送按下导致个别应用的单击异常（例如有的应用只在 DOWN 时响应） | 托盘单击失效 | 松手时一定补发 DOWN+UP；保留按应用的白名单 `trayImmediateDown`，名单里的应用按下就立即发送，代价是这些图标需要 Alt+拖动 |
| 托盘闪烁误判（动态图标） | 托盘和 Dock 上的提示乱亮 | 4.6 里的动态图标判定 + 忽略列表；30 分钟回归测试 |
| 托盘图标与 Dock 项匹配失败（多进程应用、辅助进程持有托盘） | 托盘有红点、Dock 没角标 | 4.3 的多级匹配 + 安装目录前缀 + `badgeAliases`；匹配失败写日志 |
| 激活清除过早或过晚 | 提示“清不掉”或“一闪就没” | 无数字来源激活即清、有数字来源以应用为准；F2-AC4/AC5 覆盖 |
| `TaskbandHWND` 中继改变了 ITaskbarList 的路由 | 应用的任务栏进度或角标异常；AquaShell 崩溃后状态丢失 | 全部原样转发给 Explorer；退出时 `RemoveProp` + 广播 `TaskbarCreated`；F2-AC9 专门验证 |
| 跳转列表内部 COM 接口在新版 Windows 上变化 | 崩溃或读不到 | 只在 QI 成功后调用；独立线程 + 超时；自动降级到 B；`jumpListMethod` 可以手动强制 |
| AppID 哈希或规范化算错 | B 方法找不到文件 | 用本机实际文件反推测试向量；记录未命中的日志（只记 AppID，不记内容） |
| 隐私：跳转列表内容、窗口标题很敏感 | 泄漏 | 日志不记跳转列表条目和窗口标题，只记数量、来源类型和 exe 名 |
| 杀毒软件误报（PRD §14 #12） | 被拦截 | 不注入、不 hook、不下载代码；只用 `RegisterShellHookWindow`、窗口属性和公开文件 API |

---

## 10. 给实施 agent 的硬约束

1. **先读**：`PRD-native.md` 的 §0、§14，再读本任务书；需要行为细节时再读对应源码。
2. **备份**：修改任何文件前，复制一份 `<文件>.bak-<YYYYMMDD-HHMM>`。构建前把 `zig-out\bin\AquaShell.exe` 备份成 `AquaShell.exe.bak-<时间戳>`。`.gitignore` 已经忽略 `*.bak-*`，不会被提交。
3. **构建**：`%LOCALAPPDATA%\AquaShellDev\toolchain\zig-x86_64-windows-0.15.2\zig.exe build`（在仓库根目录运行），输出在 `zig-out\bin\AquaShell.exe`。C 代码必须在 `-Wall -Wextra -Werror` 下零警告。新的 `.c/.cpp` 文件要加进 `build.zig`；纯逻辑模块要加进 `tests/m0_tests.zig` 的测试列表。
4. **重启 AquaShell**：先运行 `zig-out\bin\AquaShell.exe --quit`，确认进程退出（没退出就结束残留进程），再启动新的 exe。**用户经常在用这台电脑**：不要关闭、移动或操作用户自己的应用窗口；测试用自己写的测试程序或 PowerShell 窗体。
5. **不能破坏**（每个里程碑都要回归一遍）：
   - Dock 点击穿透：`dock_view.c` `sync_input_region`（:345）
   - 隐藏 Windows 任务栏 + 设置项 `hideSystemTaskbar`
   - 菜单栏托盘宿主：`tray_host.c` 的转发、Z 序守卫、`TaskbarCreated` 多轮广播
   - AppBar 工作区修复：`as_tray_host_appbar_bypass_begin/end`、`verify_work_area`（`shell_host.c`）。最大化窗口必须夹在菜单栏和 Dock 之间：在 2560×1440、125% 缩放下，工作区应为 `0,35,2560,1350`
6. **禁止**：注入或 hook 其他进程；`TerminateProcess` 用户应用；默认要求管理员；把跳转列表内容或窗口标题写进日志或配置；读取或复制 `C:\Users\15706\.openmausbot\` 下的任何文件；修改 `D:\Trae CN`。
7. **提交**：每个里程碑一个本地 commit（中英文说明），**不要 push**，不要改写历史（不 amend 已有提交、不 rebase、不 force），不要删除用户文件。
8. **汇报**：每个里程碑结束时，列出改动的文件及行号、验收表逐项结果（实测数据或截图路径）、备份文件清单、已知问题。

---


## 11. 测试计划汇总

- **单测**（`tests/m0_tests.zig` 引入的 C 模块，纯逻辑，不依赖窗口）：
  - 托盘 key 生成，`trayLayout` 合并、裁剪
  - 拖动状态机，延迟按下的点击合成序列
  - 注意力服务：`as_attention_match`、闪烁检测状态机、数字提取、清除规则、跳动触发（见 4.10）
  - 跳转列表 B 方法：`customDestinations-ms` 解析，用仓库里的**合成**测试文件，不要提交真实用户数据；CRC-64 AppID 哈希
  - 配置往返（parse → serialize → parse）
- **测试程序**（`tests/tools/`，只在需要时编译，不进入发布包）：
  - `tray_probe`：注册托盘图标，记录回调消息（F1）
  - `tray_blinker`：托盘交替图标 + 一个普通窗口（F2）
  - `flash_probe`：`FlashWindowEx`（F2）
  - `overlay_probe`：`ITaskbarList3::SetOverlayIcon` 和 `SetProgressValue`（F2）
  - `title_probe`：改自己的窗口标题（F2）
  - `jumplist_writer`：用公开的 `ICustomDestinationList` 给自己写一个自定义分类和任务，用来做 F4 的可控测试
- **手测**：按各功能验收表逐项操作。真实应用（微信、Chrome）只做**观察**类测试，不替用户发消息、不改用户应用的设置；需要真实消息时请用户配合。
- **回归**：每个里程碑结束时检查 10.5 里的四项，外加：开机自启、Explorer 重启（结束并重开 explorer.exe）、切换 `trayIcons`、切换 Dock 自动隐藏。

---

## 12. 可直接粘贴的开工提示词

```
你要在 AquaShell 原生主线（Windows，Zig 0.15.2 构建，C/C++；仓库 C:\Users\15706\Desktop\macOS，基线 main@bfa8a5b）实现一组新功能：菜单栏托盘图标拖拽排序和隐藏到折叠区；托盘图标和 Dock 图标统一的新消息提示（红点 / 数字角标）；Dock 自由添加固定；Dock 右键跳转列表。

先完整阅读：
1) docs\TASK-tray-dock-notifications.md（本次任务书，含代码定位、设计、验收标准、里程碑 M1–M7）
2) PRD-native.md 的 §0（已定决策与硬规则）和 §14（已知陷阱）

然后只做里程碑 M1（托盘稳定键 + 持久化顺序/隐藏）。做完后停下来，按任务书 §10 第 8 条汇报，等我确认再继续 M2。不要做通知横幅或通知中心（已明确不做）。

硬性要求：
- 改任何文件前先备份为 <文件>.bak-<YYYYMMDD-HHMM>；构建前备份 zig-out\bin\AquaShell.exe。
- 构建：%LOCALAPPDATA%\AquaShellDev\toolchain\zig-x86_64-windows-0.15.2\zig.exe build，-Werror 下零警告；新的纯逻辑模块要加单测。
- 重启：先 zig-out\bin\AquaShell.exe --quit，再启动新的 exe。不要碰用户正在用的应用窗口，测试用自己的测试程序或 PowerShell 窗体。
- 不能破坏：Dock 点击穿透（dock_view.c sync_input_region）、隐藏系统任务栏、菜单栏托盘宿主（tray_host.c 转发和 Z 序守卫）、最大化工作区修复（工作区 0,35,2560,1350）。
- 禁止注入或 hook 其他进程、禁止默认要求管理员、禁止在日志或配置里写跳转列表内容或窗口标题、禁止读取 C:\Users\15706\.openmausbot\ 下的文件、不要动 D:\Trae CN。
- 每个里程碑一个本地 commit，不要 push，不要改写历史。
```
