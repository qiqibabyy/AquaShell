# QuickLook 功能兼容实施计划

**目标** 在 AquaShell 内保留原生预览，并提供可切换的 QL-Win 兼容模式，覆盖上游的预览器、插件和入口。

**架构** 原生面板继续服务图片、文本、PDF 和目录，补充目录条目打开、ZIP 目录和键盘导航。兼容模式委托给独立运行的官方便携版，由当前模式接管空格。切回原生模式时，结束由 AquaShell 管理的兼容进程。

**技术栈** Win32、C17/C++17、WIC、Direct2D、Zig 0.15.2、QuickLook 官方便携版。

**范围** [上游格式清单](https://github.com/QL-Win/QuickLook/blob/master/SUPPORTED_FORMATS.md) · [插件与集成](https://github.com/QL-Win/QuickLook#extend) · [官方选项](https://github.com/QL-Win/QuickLook/blob/master/OPTIONS.md)

- [x] 在 `src/panels/quick_look_panel.c` 补目录条目打开，并在 `src/apps/dock_actions.c` 回传系统执行结果。用中文、空格、带百分号名称和失败反馈做隔离验证。
- [x] 在 `src/panels/quick_look_content.cpp` 增加 ZIP 中央目录预览。将档案行设为只读，验证异常档案、上限和压缩包内路径。
- [x] 在 `src/shell/quick_look_trigger.cpp` 补多选和页面导航。独立验证焦点项查询、触发器启停和导航键分派。
- [x] 添加兼容组件进程管理、设置、部署脚本和入口。以真实便携版验证启动、PDF 预览、切回原生和退出回退。以模拟进程补测缺组件与外部既有实例。
- [x] 在隔离 Windows 桌面核对官方 4.5.0 的 PNG、PDF、WAV、DOCX 和 OBJ 的实际内容控件，原生模式另测文本、文件夹、ZIP 和启动恢复。
- [x] 混合模式：兼容模式下文件夹和 ZIP 走原生预览，其他文件经管道 `Invoke` 交给官方引擎；引擎管道就绪后再装 AquaShell 钩子，保证钩子顺序在前。已用真实 4.6.0 引擎验证管道打开与关闭预览、类型判断和 24 次启停。
- [ ] 单独验收视频、字体、HTML、其他格式、实际打开或保存对话框、第三方文件管理器和扩展插件。

**2026-12-02 更新：按使用者要求停用并移除兼容模式。** AquaShell 只保留原生空格预览，设置项、`quickLookCompatibility` 配置字段、官方组件启动代码和安装脚本均已删除，旧配置里的该字段读取时忽略。移除前的代码和已安装组件备份在 `%LOCALAPPDATA%\AquaShellDev\backup-quicklook-compat-20261202`。
