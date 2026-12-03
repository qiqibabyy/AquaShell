# M4 托盘与 Dock 提示实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将 M3 的注意力状态显示为托盘红点和 Dock 角标。

**Architecture:** 托盘使用同一应用的注意力状态和保留的正常帧。Dock 使用独立的 DirectComposition 角标视觉层，在状态改变时复用已有图标位置。

**Tech Stack:** Win32、Direct2D、DirectWrite、DirectComposition、Zig 0.15.2。

**Spec:** `TASK-tray-dock-notifications.md` 第 4.4、4.7、4.9、7 节。

- [x] 在 `config.h`、`config.c` 和 `settings_panel.c` 接通托盘样式、Dock 角标样式和跳动策略，原有 JSON 使用任务书默认值。
- [x] 在 `tray_host.c` 保留正常图标帧，在 `menubar_view.c` 与 `tray_overflow.c` 绘制图标和折叠箭头红点。
- [x] 在 `dock_view.c` 与 `render_backend.cpp` 绘制 Dock 红点和数字角标，随图标动画和拖动变换。
- [x] 在 `shell_host.c` 同步托盘与 Dock，验证角标更新时窗口区域保持一致。
- [x] 构建原生版本，运行单测和隔离渲染验证，再替换运行版本。
