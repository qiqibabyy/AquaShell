# AquaShell A5–A6 实施计划

目标是补齐新版设置、实时外观和最终回归。技术栈沿用 Win32、D2D、DComp 和 Zig 0.15.2。需求来自 docs/TASK-dock-pin-appearance-settings.md §4.8–5.8、§7、§9。

- [x] A4 用真实窗口截图核对 Mica 与单组标题按钮。
- [x] A5 在 config.c 复用现有 JSON 读写，支持独立主题文件。在 settings_logic.c 定义内置预设和版本化预览消息。
- [x] A5 在 settings_panel.c 合并预览事件，在 shell_host.c 应用和撤销临时外观。添加 sp_pages_appearance.c 与 sp_preview.c，复用材质解析、控件和 D2D 配方。
- [x] A5 将现有设置接入新页面布局。Dock 列表复用 Shell 拖入解析和图标缓存，并保留覆盖前的设置功能。
- [x] A5 编译、单测、自检，通过后提交并补浅色、深色截图。
- [ ] A6 检查背板生命周期与合成开销，记录空闲内存、CPU、可执行文件及手测覆盖范围，独立提交。
