const std = @import("std");
const builtin = @import("builtin");

// Single source of truth for AquaShell version (injected into C code and Win32 VERSIONINFO).
const default_app_version = std.SemanticVersion{ .major = 0, .minor = 1, .patch = 0 };

pub fn build(b: *std.Build) void {
    const version_str = b.option(
        []const u8,
        "version",
        "Override application semantic version (default: 0.1.0)",
    ) orelse b.fmt("{d}.{d}.{d}", .{
        default_app_version.major,
        default_app_version.minor,
        default_app_version.patch,
    });
    const parsed_ver = std.SemanticVersion.parse(version_str) catch
        @panic("Invalid -Dversion value; expected semantic version like 0.1.0");
    const version_file_str = b.fmt("{d}.{d}.{d}.0", .{ parsed_ver.major, parsed_ver.minor, parsed_ver.patch });
    const version_csv = b.fmt("{d},{d},{d},0", .{ parsed_ver.major, parsed_ver.minor, parsed_ver.patch });
    const version_c_str = b.fmt("\"{s}\"", .{version_str});
    const version_wide_str = b.fmt("L\"{s}\"", .{version_str});
    const version_file_c_str = b.fmt("\"{s}\"", .{version_file_str});

    const default_target: std.Target.Query = if (builtin.os.tag == .windows)
        .{ .os_tag = .windows, .abi = .gnu }
    else
        .{ .cpu_arch = .x86_64, .os_tag = .windows, .abi = .gnu };

    const target = b.standardTargetOptions(.{
        .default_target = default_target,
    });

    const optimize: std.builtin.OptimizeMode = b.option(
        std.builtin.OptimizeMode,
        "optimize",
        "Optimization mode (default: ReleaseSafe; supports Debug, ReleaseSafe, ReleaseFast, ReleaseSmall)",
    ) orelse switch (b.release_mode) {
        .off, .any, .safe => std.builtin.OptimizeMode.ReleaseSafe,
        .fast => std.builtin.OptimizeMode.ReleaseFast,
        .small => std.builtin.OptimizeMode.ReleaseSmall,
    };

    const c_flags: []const []const u8 = &.{
        "-std=c17",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-DUNICODE",
        "-D_UNICODE",
        "-DWIN32_LEAN_AND_MEAN",
    };

    const cpp_flags: []const []const u8 = &.{
        "-std=c++17",
        "-fno-exceptions",
        "-fno-rtti",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-DUNICODE",
        "-D_UNICODE",
        "-DWIN32_LEAN_AND_MEAN",
    };

    const app_mod = b.createModule(.{
        .target = target,
        .optimize = optimize,
        .link_libc = true,
        .strip = optimize != .Debug,
    });

    app_mod.addIncludePath(b.path("src"));
    app_mod.addCMacro("AS_VERSION_STR", version_c_str);
    app_mod.addCMacro("AS_VERSION_WIDE", version_wide_str);
    app_mod.addCMacro("AS_VERSION_FILE_STR", version_file_c_str);
    app_mod.addCMacro("AS_VERSION_CSV", version_csv);
    app_mod.addCSourceFiles(.{
        .files = &.{
            "src/native/main.c",
            "src/core/cli.c",
            "src/core/paths.c",
            "src/core/log.c",
            "src/core/crash_dump.c",
            "src/core/config.c",
            "src/core/autostart.c",
            "src/core/recovery.c",
            "src/core/watchdog.c",
            "src/core/updater.c",
            "src/render/anim.c",
            "src/shell/instance.c",
            "src/shell/appbar.c",
            "src/shell/fullscreen.c",
            "src/shell/menubar_overlap.c",
            "src/shell/hotkeys.c",
            "src/shell/monitors.c",
            "src/shell/shell_host.c",
            "src/shell/shell_selftest.c",
            "src/shell/desktop_icons_plan.c",
            "src/shell/dock_window_transition.c",
            "src/shell/tray_layout.c",
            "src/shell/tray_host.c",
            "src/shell/tray_import.c",
            "src/shell/taskband_relay.c",
            "src/apps/attention.c",
            "src/apps/shortcut_reader.c",
            "src/apps/icon_cache.c",
            "src/apps/app_catalog.c",
            "src/apps/window_scan.c",
            "src/apps/dock_actions.c",
            "src/apps/dock_folder.c",
            "src/apps/pin_resolve.c",
            "src/apps/pin_resolve_shell.c",
            "src/search/pinyin.c",
            "src/search/calculator.c",
            "src/search/file_index.c",
            "src/search/spotlight_search.c",
            "src/status/menu_status.c",
            "src/status/wifi_networks.c",
            "src/status/input_method.c",
            "src/panels/panel_launcher.c",
            "src/panels/notes_store.c",
            "src/panels/notes_text.c",
            "src/panels/notes_chrome.c",
            "src/panels/notes_panel.c",
            "src/panels/notes_quick.c",
            "src/panels/quick_look_syntax.c",
            "src/panels/quick_look_panel.c",
            "src/panels/control_center.c",
            "src/panels/calendar_panel.c",
            "src/panels/launchpad_layout.c",
            "src/panels/launchpad_store.c",
            "src/panels/launchpad_transfer.c",
            "src/panels/launchpad_panel.c",
            "src/panels/spotlight_panel.c",
            "src/panels/settings_logic.c",
            "src/panels/settings_panel.c",
            "src/panels/sp_anim.c",
            "src/panels/sp_widgets.c",
            "src/panels/sp_color_picker.c",
            "src/panels/sp_dialogs.c",
            "src/panels/sp_pin_settings.c",
            "src/panels/sp_preview.c",
            "src/panels/sp_settings_search.c",
            "src/panels/sp_pages_appearance.c",
            "src/panels/sp_pages_general.c",
            "src/panels/sp_pages_dock.c",
            "src/panels/sp_pages_menubar.c",
            "src/panels/sp_pages_launchpad.c",
            "src/panels/sp_pages_search.c",
            "src/panels/sp_pages_about.c",
            "src/panels/sp_pages_widgets.c",
            "src/ui/dock_view.c",
            "src/ui/dock_metrics.c",
            "src/ui/dock_backdrop.c",
            "src/ui/dock_drop.c",
            "src/ui/popup_menu.c",
            "src/ui/confirm_dialog.c",
            "src/ui/menubar_view.c",
            "src/ui/surface_style.c",
            "src/ui/surface_env.c",
            "src/ui/tray_drag.c",
            "src/ui/tray_overflow.c",
        },
        .flags = c_flags,
    });

    app_mod.addCSourceFiles(.{
        .files = &.{
            "src/render/render_backend.cpp",
            "src/render/transition_gpu.cpp",
            "src/render/host_backdrop.cpp",
            "src/render/tsf_input.cpp",
            "src/shell/virtual_desktop.cpp",
            "src/shell/desktop_icons.cpp",
            "src/shell/quick_look_trigger.cpp",
            "src/panels/quick_look_content.cpp",
            "src/panels/quick_look_media.cpp",
            "src/panels/quick_look_host.cpp",
            "src/apps/jumplist.cpp",
            "src/apps/login_items.cpp",
            "src/status/system_controls.cpp",
        },
        .flags = cpp_flags,
    });

    app_mod.addWin32ResourceFile(.{
        .file = b.path("src/native/resources.rc"),
        .flags = &.{
            b.fmt("/DAS_VERSION_CSV={s}", .{version_csv}),
            b.fmt("/DAS_VERSION_FILE_STR={s}", .{version_file_c_str}),
        },
    });

    const system_libs: []const []const u8 = &.{
        "user32",
        "gdi32",
        "shell32",
        "advapi32",
        "bcrypt",
        "dwmapi",
        "ole32",
        "oleaut32",
        "uuid",
        "version",
        "wlanapi",
        "iphlpapi",
        "ws2_32",
        "wbemuuid",
        "d3d11",
        "dxgi",
        "d2d1",
        "dwrite",
        "dcomp",
        "windowscodecs",
        "imm32",
        "comdlg32",
        "comctl32",
        "shlwapi",
        "winhttp",
    };
    for (system_libs) |lib| {
        app_mod.linkSystemLibrary(lib, .{});
    }

    const exe = b.addExecutable(.{
        .name = "AquaShell",
        .root_module = app_mod,
        .win32_manifest = b.path("src/native/app.manifest"),
    });
    exe.subsystem = .Windows;
    if (target.result.abi == .gnu) {
        exe.mingw_unicode_entry_point = true;
    }

    b.installArtifact(exe);

    const install_assets = b.addInstallDirectory(.{
        .source_dir = b.path("assets"),
        .install_dir = .bin,
        .install_subdir = "assets",
    });
    b.getInstallStep().dependOn(&install_assets.step);

    const install_license = b.addInstallBinFile(b.path("LICENSE"), "assets/LICENSE.txt");
    b.getInstallStep().dependOn(&install_license.step);

    const install_recover = b.addInstallBinFile(
        b.path("scripts/AquaShell-Recover.bat"),
        "AquaShell-Recover.bat",
    );
    b.getInstallStep().dependOn(&install_recover.step);

    const run_cmd = b.addRunArtifact(exe);
    run_cmd.step.dependOn(b.getInstallStep());
    if (b.args) |args| {
        run_cmd.addArgs(args);
    }
    const run_step = b.step("run", "Run the native AquaShell core");
    run_step.dependOn(&run_cmd.step);

    const selftest_cmd = b.addRunArtifact(exe);
    selftest_cmd.step.dependOn(b.getInstallStep());
    selftest_cmd.addArg("--selftest");
    const selftest_step = b.step("selftest", "Run R-AC1..R-AC6 D2D/DComp & fullscreen self-test");
    selftest_step.dependOn(&selftest_cmd.step);

    const test_mod = b.createModule(.{
        .root_source_file = b.path("tests/all_tests.zig"),
        .target = target,
        .optimize = optimize,
        .link_libc = true,
    });
    test_mod.addIncludePath(b.path("src"));
    test_mod.addCMacro("AS_VERSION_STR", version_c_str);
    test_mod.addCMacro("AS_VERSION_WIDE", version_wide_str);
    test_mod.addCMacro("AS_VERSION_FILE_STR", version_file_c_str);
    test_mod.addCMacro("AS_VERSION_CSV", version_csv);
    test_mod.addAnonymousImport("pinyin_bin", .{
        .root_source_file = b.path("assets/pinyin.bin"),
    });
    test_mod.addCSourceFiles(.{
        .files = &.{
            "src/core/cli.c",
            "src/core/paths.c",
            "src/core/log.c",
            "src/core/crash_dump.c",
            "src/core/config.c",
            "src/core/autostart.c",
            "src/core/recovery.c",
            "src/core/watchdog.c",
            "src/core/updater.c",
            "src/render/anim.c",
            "src/shell/fullscreen.c",
            "src/shell/hotkeys.c",
            "src/shell/monitors.c",
            "src/shell/desktop_icons_plan.c",
            "src/shell/tray_layout.c",
            "src/shell/tray_import.c",
            "src/apps/attention.c",
            "src/apps/shortcut_reader.c",
            "src/apps/app_catalog.c",
            "src/apps/window_scan.c",
            "src/apps/dock_actions.c",
            "src/apps/dock_folder.c",
            "src/apps/pin_resolve.c",
            "src/apps/pin_resolve_shell.c",
            "src/search/pinyin.c",
            "src/search/calculator.c",
            "src/search/file_index.c",
            "src/search/spotlight_search.c",
            "src/panels/launchpad_layout.c",
            "src/panels/launchpad_store.c",
            "src/panels/launchpad_transfer.c",
            "src/panels/settings_logic.c",
            "src/panels/notes_store.c",
            "src/panels/notes_text.c",
            "src/panels/quick_look_syntax.c",
            "src/panels/sp_anim.c",
            "src/status/menu_status.c",
            "src/status/wifi_networks.c",
            "src/status/input_method.c",
            "src/ui/dock_drop.c",
            "src/ui/dock_metrics.c",
            "src/ui/surface_style.c",
            "src/ui/tray_drag.c",
        },
        .flags = c_flags,
    });
    test_mod.addCSourceFiles(.{
        .files = &.{
            "src/shell/virtual_desktop.cpp",
            "src/panels/quick_look_content.cpp",
        },
        .flags = cpp_flags,
    });
    test_mod.linkSystemLibrary("user32", .{});
    test_mod.linkSystemLibrary("gdi32", .{});
    test_mod.linkSystemLibrary("windowscodecs", .{});
    test_mod.linkSystemLibrary("shell32", .{});
    test_mod.linkSystemLibrary("advapi32", .{});
    test_mod.linkSystemLibrary("dwmapi", .{});
    test_mod.linkSystemLibrary("ole32", .{});
    test_mod.linkSystemLibrary("uuid", .{});
    test_mod.linkSystemLibrary("version", .{});
    test_mod.linkSystemLibrary("wlanapi", .{});
    test_mod.linkSystemLibrary("iphlpapi", .{});
    test_mod.linkSystemLibrary("ws2_32", .{});
    test_mod.linkSystemLibrary("shlwapi", .{});
    test_mod.linkSystemLibrary("oleaut32", .{});
    test_mod.linkSystemLibrary("imm32", .{});
    test_mod.linkSystemLibrary("winhttp", .{});
    test_mod.linkSystemLibrary("bcrypt", .{});

    const unit_tests = b.addTest(.{
        .name = "aquashell-native-tests",
        .root_module = test_mod,
    });
    const run_unit_tests = b.addRunArtifact(unit_tests);
    const test_step = b.step("test", "Run native headless unit tests");
    test_step.dependOn(&run_unit_tests.step);

    // Optional one-click Setup installer embedding a portable ZIP payload via -Dsetup-payload=...
    const setup_payload = b.option(
        []const u8,
        "setup-payload",
        "Repo-relative path to portable ZIP archive embedded inside AquaShell-Setup.exe",
    ) orelse "LICENSE";
    const setup_mod = b.createModule(.{
        .root_source_file = b.path("src/installer/payload.zig"),
        .target = target,
        .optimize = optimize,
        .link_libc = true,
        .strip = optimize != .Debug,
    });
    setup_mod.addAnonymousImport("setup_payload", .{
        .root_source_file = b.path(setup_payload),
    });
    setup_mod.addCMacro("AS_VERSION_WIDE", version_wide_str);
    setup_mod.addCSourceFiles(.{
        .files = &.{"src/installer/setup_main.c"},
        .flags = c_flags,
    });
    setup_mod.addWin32ResourceFile(.{
        .file = b.path("src/installer/setup.rc"),
        .flags = &.{
            b.fmt("/DAS_VERSION_CSV={s}", .{version_csv}),
            b.fmt("/DAS_VERSION_FILE_STR={s}", .{version_file_c_str}),
        },
    });
    const setup_libs: []const []const u8 = &.{
        "user32", "gdi32", "shell32", "advapi32", "ole32", "uuid", "dwmapi", "comctl32",
    };
    for (setup_libs) |lib| {
        setup_mod.linkSystemLibrary(lib, .{});
    }
    const setup_exe = b.addExecutable(.{
        .name = "AquaShell-Setup",
        .root_module = setup_mod,
        .win32_manifest = b.path("src/native/app.manifest"),
    });
    setup_exe.subsystem = .Windows;
    const install_setup = b.addInstallArtifact(setup_exe, .{});
    const setup_step = b.step("setup", "Build one-click AquaShell-Setup.exe installer");
    setup_step.dependOn(&install_setup.step);
}
