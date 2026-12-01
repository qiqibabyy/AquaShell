# M5 Dock 固定入口实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task.

**Goal:** 补齐任务书第 5 节的 Dock 固定入口、快捷方式和上限提示。

**Architecture:** AquaShell 主进程持有 Dock 排序和配置。启动台面板在独立进程运行，通过带超时的窗口消息申请固定或移除。现有的外部文件拖入和 Dock 内部拖动复用同一套插入逻辑。

**Tech Stack:** Win32、C、DirectComposition、Zig 0.15.2。

**Spec:** `TASK-tray-dock-notifications.md` 第 5 节及 M5。

- [x] 扩展 `dock_drop.c`、`window_scan.c` 和 `app_catalog.c` 来接收标准快捷方式、生成 AUMID 固定项及定位已有固定项。补充单测。
- [x] 在 `dock_view.c` 与 `shell_host.c` 支持运行项按位置固定，以及限制提示和插入位置反馈。
- [x] 在 `launchpad_panel.c` 中接入右键固定、移除和拖入 Dock。保留启动台翻页、点击和现有文件拖放。
- [x] 构建、运行单测和隔离自检，核对运行版本。真实桌面上的启动台拖放和 ClickOnce 启动仍待手测。
