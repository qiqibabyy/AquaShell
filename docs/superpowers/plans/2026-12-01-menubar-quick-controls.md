# Menu Bar Quick Controls Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Menu bar and Control Center act directly instead of jumping to Windows Settings: input-method and settings items in the menu bar, one-click Do Not Disturb and Bluetooth, a battery menu, one dedicated settings entry, and a user-arranged order for menu bar items and Control Center modules.

**Architecture:** System toggles live in `src/status/system_controls.cpp` (Do Not Disturb via the QuietHours COM server that the Windows 11 toggle uses, Bluetooth via the WinRT `Windows.Devices.Radios.Radio` ABI, power mode via powrprof overlay schemes). Input-method state lives in a new `src/status/input_method.c`. The menu bar gains slots for input, Bluetooth and settings; clicks map to direct actions or popup menus built in `shell_host.c`. Item order is the existing `menuBar.items` list; Control Center modules get a new `menuBar.controlCenter` list. Both are arranged in Settings → 菜单栏 with the existing drag list.

**Tech Stack:** C17 / C++17 Win32, Zig 0.15.2 build, DirectComposition renderer, Zig unit tests (`tests/m0_tests.zig`).

**Spec:** User request (2026-12-01): "菜单栏加上当前输入法和设置；勿扰模式点击就可以打开；蓝牙也可快捷开关；电量打开就是显示电量；这些都不要做成直接跳转到设置页面的；设置做一个专门的入口；用户可以自定义摆放。"

## Global Constraints

- All UI copy in Simplified Chinese; source strings use `\uXXXX` escapes.
- No new link-time dependencies: WinRT and powrprof entry points are resolved with `GetProcAddress`.
- Only the dedicated settings entry (menu bar gear / Control Center "设置") opens Settings pages; Wi-Fi page keeps its "更多 Wi-Fi 设置" link because it copies Windows.
- Existing configs migrate once (`menuBar.itemsRevision` < 2 adds `input` at the front and `settings` before `clock`).
- Commit locally only; never commit `PRD.md` deletion or other threads' untracked docs.

---

### Task 1: System toggles (Do Not Disturb, Bluetooth, power mode)

**Files:**
- Modify: `src/status/system_controls.h`, `src/status/system_controls.cpp`

**Interfaces:**
- Produces:
  - `AsRadioState as_ctrl_get_focus_state(void);` / `BOOL as_ctrl_set_focus_state(BOOL on);` — QuietHours CLSID `f53321fa-34f8-4b7f-b9a3-361877cb94cf`, `IQuietHoursSettings` `6bff4732-81ec-4ffb-ae67-b6c1bc29631f` (vtable: 3 get_UserSelectedProfile, 4 put_UserSelectedProfile, 8 get_QuietMomentsManager, 12 get_ActiveProfile). On = active profile != `Microsoft.QuietHoursProfile.Unrestricted`. Off also ends an automatic rule (`IQuietMomentsManager` `b0217783-…`, slot 5 TurnOffCurrentlyActiveQuietMoment).
  - `as_ctrl_get_bluetooth_state` / `as_ctrl_set_bluetooth_state` reimplemented with `Radio.GetRadiosAsync` → `IRadio::SetStateAsync`, polling `IAsyncInfo` (`00000036-0000-0000-C000-000000000046`).
  - `typedef enum { AS_POWER_MODE_UNKNOWN, AS_POWER_MODE_EFFICIENCY, AS_POWER_MODE_BALANCED, AS_POWER_MODE_PERFORMANCE } AsPowerMode;` with `as_ctrl_get_power_mode` / `as_ctrl_set_power_mode` (overlay GUIDs 961cc777-…, all-zero, ded574b5-…).

- [ ] Implement, build, verify read paths from a scratch run (`--selftest` must not toggle anything).
- [ ] Manually toggle DND on/off once and confirm with the QuietHours read path.

### Task 2: Input method module

**Files:**
- Create: `src/status/input_method.h`, `src/status/input_method.c`
- Modify: `build.zig` (app + test sources), `tests/m0_tests.zig`

**Interfaces:**
- `void as_input_label(LANGID lang, BOOL ime_open, DWORD conversion, wchar_t *out, size_t cap);` — zh: "中"/"英", ja: "あ"/"A", ko: "한"/"A", others: two-letter ISO code upper-case ("EN").
- `BOOL as_input_query(HWND target, AsInputState *out);` (`hkl`, `lang`, `ime_open`, `conversion`, `label[8]`).
- `int as_input_list_layouts(AsInputLayout *out, int cap);` (`hkl`, `name[96]`).
- `void as_input_activate(HWND target, HKL hkl);` / `void as_input_set_native(HWND target, BOOL native);`

- [ ] Test `as_input_label` for 0x0804 open+native → "中", 0x0804 closed → "英", 0x0409 → "EN", 0x0411 open+native → "あ".

### Task 3: Item order helpers and config

**Files:**
- Modify: `src/core/config.h/.c` (`cc_modules[AS_MAX_CC_MODULES][24]`, `cc_module_count`, `items_revision`; JSON `controlCenter`, `itemsRevision`; defaults; migration), `src/panels/settings_logic.c`, `src/panels/settings_panel.h`, `tests/m0_tests.zig`

**Interfaces:**
- `int as_settings_item_layout(char (*items)[24], int count, const char *const *all, int all_count, const char **out_ids, BOOL *out_visible);` — visible items in stored order, then the rest in canonical order.
- `void as_settings_item_apply(char (*items)[24], int *count, int cap, const char *const *ids, const BOOL *visible, int n);`
- `as_settings_toggle_menubar_item` keeps the user's order (remove in place; add before a trailing `clock`).
- `const char *const *as_settings_menubar_catalog(int *n)` / `as_settings_cc_catalog(int *n)`.

- [ ] Tests: toggle keeps order; layout/apply round trip after a move; migration adds `input`/`settings` once; `controlCenter` round-trips.

### Task 4: Menu bar items and actions

**Files:**
- Modify: `src/ui/menubar_view.h/.c`, `src/shell/shell_host.c`

- New slots `AS_BAR_INPUT`, `AS_BAR_BLUETOOTH`, `AS_BAR_SETTINGS`; `as_menubar_set_quick_state(focus_on, bt_state, input_label)`.
- Clicks: focus → toggle DND; bluetooth → toggle on a worker thread; input → layout menu (+ 中/英 rows for Chinese IMEs) targeting the foreground window captured at click; battery → battery menu (percent, source, remaining time, power-mode radio rows); settings → settings menu (AquaShell 设置…, 系统设置, 显示, 声音, 网络和 Internet, 蓝牙和设备, 电源和电池, 通知, 时间和语言).
- `AS_MSG_SHOW_SETTINGS_MENU` lets Control Center ask the shell to open the same menu.
- Poll input label every 250 ms (existing 250 ms timer), DND/Bluetooth with the 2 s status tick.

### Task 5: Control Center

**Files:**
- Modify: `src/panels/control_center.c`

- Tiles and sliders follow `menuBar.controlCenter`; tiles fill a two-column grid.
- Focus tile → 勿扰模式 toggle; Bluetooth tile → direct toggle with "切换失败" feedback.
- Footer: single "设置…" button → posts `AS_MSG_SHOW_SETTINGS_MENU` and closes.
- Selftest covers a custom module order.

### Task 6: Settings page

**Files:**
- Modify: `src/panels/sp_pages_menubar.c`

- "状态项" and "控制中心" sections become drag lists with visibility switches.

### Task 7: Verify and ship

- [ ] `zig build`, `zig build test`, `--selftest` (known Dock 186 failure noted), redeploy, visual check when the screen is free, commit locally.
