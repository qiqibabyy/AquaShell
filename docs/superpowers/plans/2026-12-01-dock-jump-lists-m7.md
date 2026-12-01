# M7 Dock 跳转列表实施计划

**目标** 读取应用的 Windows 跳转列表，接入 Dock 右键菜单和当前用户的登录启动选项。

- [x] 用独立 STA 探针核对本机的只读 COM 接口。实现显式 AppID、规范化路径和只读文件兜底。
- [x] 解析分组、项目、任务和图标。使用短期缓存与异步更新，执行项目也在 STA 中进行。
- [x] 用 M6 右键菜单显示分组与条目，在「选项」下接入当前用户的启动快捷方式。
- [x] 跑过本机两种读取模式的探针、合成文件测试、构建、57 项单测和隔离自检。

Windows 11 构建 26100 的自动列表使用版本 6。读取探针在本机验证了 Chrome、Edge、资源管理器、记事本与 VS Code 的两条读取路径。日志仅记录哈希、分组和条目数以及耗时。依据是 [Open-Shell 的只读接口用法](https://github.com/Open-Shell/Open-Shell-Menu/blob/master/Src/StartMenu/StartMenuDLL/JumpLists.cpp) 和 [libyal 文件格式说明](https://github.com/libyal/dtformats/blob/main/documentation/Jump%20lists%20format.asciidoc)。
