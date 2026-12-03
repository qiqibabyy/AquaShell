# AquaShell 空格预览实施计划

> 按以下任务分别实现入口、解码、面板和集成，最后验证 Windows 输入和实际文件格式。

**目标** 在资源管理器或桌面选中文件后，空格打开原生预览，方向键跟随选择，Esc 或空格关闭，Enter 用默认应用打开。

**架构** 入口通过 Win32 键盘与焦点事件识别文件视图，后台通过 Shell 接口读取选中项。面板保持资源管理器焦点，使用 Direct2D 绘制，读取任务在独立线程处理，并用请求编号丢弃过期结果。PDF 由同一可执行文件按需启动无窗口进程，通过系统接口渲染。

**技术栈** Zig 0.15.2、C17/C++17、Win32、Direct2D、WIC、Windows.Data.Pdf。

**需求** [PRD-native.md](../../../PRD-native.md#61-quick-look空格预览)

## 项目约束

- 普通用户权限，不注入资源管理器。保留 Spotlight 的组合热键。
- 文件视图以外的空格经系统照常处理。图片位图和文本读取限量，空闲时释放预览窗口和内容。
- 读取常用图片、文本、PDF。其他格式显示基本信息。用户在设置中可关闭入口。

## 1. 资源管理器与桌面入口

- [x] 添加 `src/shell/quick_look_trigger.h` 和实现。提供 `as_quick_look_trigger_start(HINSTANCE)` 与 `as_quick_look_trigger_stop()`。
- [x] 后台读取当前窗口活动视图及其选择。验证前台窗口、列表焦点及修饰键，再处理空格。方向键导航交由 Explorer，监听选择变化以更新预览。
- [x] 预览可见时，Esc 或空格关闭。Enter 关闭预览并交由 Explorer 打开当前选中项。无文件选择及焦点激活条件不匹配时放行输入。

## 2. 有界解码

- [x] 添加 `src/panels/quick_look_content.h` 与实现，提供面板解码入口 `as_ql_decode_for_panel` 和释放入口 `as_ql_content_free`。
- [x] WIC 生成目标尺寸内的 PBGRA。文本识别常见编码、截断标志和二进制内容，PDF 按页交给无窗口进程渲染。错误或未识别格式提供文件信息。
- [x] 用中文 UTF-8/UTF-16、PNG、多页 PDF、无识别扩展名及损坏样本检查实际解码结果。

## 3. 原生预览窗口

- [x] 添加 `src/panels/quick_look_panel.c` 和头文件。提供 `as_quick_look_show(HWND, const wchar_t *)`、`as_quick_look_close()`、`as_quick_look_source()` 与 `as_quick_look_open_file()`。
- [x] 按来源所在屏幕的 DPI 和工作区布置圆角窗口。使用已有 Direct2D 画布显示标题、预览内容、文件大小与修改时间，提供关闭、打开、滚动和 PDF 翻页操作。
- [x] 后台最多处理一项当前任务和一项待处理任务。窗口关闭或切换后丢弃过期内容，及时释放位图和文本。

## 4. 主程序集成与检查

- [x] 在 `build.zig` 加入模块，在 `src/shell/shell_host.c` 接入启动、重新加载设置及退出。为通用设置加开关并兼容旧配置。
- [x] 在隔离输出目录构建并通过 102 项单测。在隔离桌面通过预览、整壳和便签自检。验收预览窗口、双页 PDF、快速切换和键盘入口的启停。
- [ ] 在实际前台资源管理器和桌面核对普通空格、方向键、Esc、Enter、搜索、重命名及中文输入法。
