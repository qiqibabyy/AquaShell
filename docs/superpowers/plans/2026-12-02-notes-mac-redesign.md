# 便签 Mac 风格重绘 Implementation Plan

**Goal:** 把 AquaShell 便签从标准 Win32 控件外观改成 macOS「备忘录 + 便笺（Stickies）」风格，功能与数据格式不变。

**Architecture:** 父窗口改用 Direct2D `AsCanvas` 自绘（侧栏、列表、工具栏、红绿灯、状态栏），只保留三个原生子控件：RichEdit 正文、搜索框 EDIT、分组 EDIT。窗口去掉系统标题栏（沿用设置窗口的 `WM_NCCALCSIZE` 做法），侧栏用 Win11 Mica。菜单改用项目自带的圆角亚克力 `as_popup_menu`，确认框改用 `as_confirm_dialog`。

**Tech Stack:** C17、Win32、Direct2D/DirectWrite（`src/render`）、Zig 0.15.2 构建。

## Global Constraints

- 便签数据（index.json、RTF、正文文本）格式不变；`notes_store.c` 不改。
- `--selftest-notes` 与 `zig build test` 必须继续通过。
- 关闭便签窗口后释放画布，空闲内存目标维持在几十 MB。
- 深色、浅色、高对比度都要可用。

## Files

- Create `src/panels/notes_chrome.h/.c`：主题色、红绿灯、无标题栏窗口的 NC 处理、文字/图标绘制助手。
- Modify `src/panels/notes_panel.c`：主窗口三栏布局与绘制、自绘列表/侧栏、鼠标键盘、异步菜单；桌面贴改 Stickies 样式。
- Modify `src/panels/notes_quick.c`：快速便签改成黄色便笺卡片。
- Modify `src/panels/notes_text.c`：纸张配色换成 Mac 便笺色。
- Modify `src/render/render.h`、`render_backend.cpp`：新增 `as_bitmap_create_dot`（菜单里的颜色圆点）。
- Modify `build.zig`：加入 `notes_chrome.c`。

## Tasks

1. 渲染助手与 chrome 模块（圆点位图、主题、红绿灯、NC 处理）。
2. 主窗口：状态改为内部数组（筛选、分组、列表行、滚动），替换 LISTBOX/COMBOBOX/按钮。
3. 主窗口绘制与交互：三栏、悬停提示、右键菜单、键盘导航、滚轮。
4. 桌面贴：彩色标题条、关闭框、置顶/折叠/更多图标、双击标题折叠、右下角缩放纹。
5. 快速便签换皮。
6. 验证：`zig build test`、`AquaShell.exe --selftest-notes`、真机截图核对浅色/深色。
