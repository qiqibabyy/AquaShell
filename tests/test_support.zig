const std = @import("std");

pub const c = @cImport({
    @cInclude("core/cli.h");
    @cInclude("core/paths.h");
    @cInclude("core/log.h");
    @cInclude("core/crash_dump.h");
    @cInclude("core/config.h");
    @cInclude("core/autostart.h");
    @cInclude("core/recovery.h");
    @cInclude("core/updater.h");
    @cInclude("render/anim.h");
    @cInclude("shell/dock_window_motion.h");
    @cInclude("shell/desktop_icons.h");
    @cInclude("shell/fullscreen.h");
    @cInclude("shell/hotkeys.h");
    @cInclude("shell/monitors.h");
    @cInclude("shell/virtual_desktop.h");
    @cInclude("shell/tray_layout.h");
    @cInclude("shell/tray_import.h");
    @cInclude("apps/attention.h");
    @cInclude("apps/shortcut_reader.h");
    @cInclude("apps/app_catalog.h");
    @cInclude("apps/window_scan.h");
    @cInclude("apps/dock_actions.h");
    @cInclude("apps/dock_folder.h");
    @cInclude("apps/pin_resolve.h");
    @cInclude("search/pinyin.h");
    @cInclude("search/calculator.h");
    @cInclude("search/file_index.h");
    @cInclude("search/spotlight_search.h");
    @cInclude("panels/launchpad_panel.h");
    @cInclude("panels/launchpad_store.h");
    @cInclude("panels/notes_store.h");
    @cInclude("panels/quick_look_content.h");
    @cInclude("panels/quick_look_syntax.h");
    @cInclude("panels/settings_panel.h");
    @cInclude("panels/sp_anim.h");
    @cInclude("status/menu_status.h");
    @cInclude("status/wifi_networks.h");
    @cInclude("status/input_method.h");
    @cInclude("ui/dock_drop.h");
    @cInclude("ui/dock_metrics.h");
    @cInclude("ui/surface_style.h");
    @cInclude("ui/tray_drag.h");
    @cInclude("objbase.h");
    @cInclude("oleidl.h");
    @cInclude("shobjidl.h");
    @cInclude("shlguid.h");
    @cInclude("shellapi.h");
});

pub fn L(comptime s: []const u8) [:0]const u16 {
    return std.unicode.utf8ToUtf16LeStringLiteral(s);
}

pub fn setWide(dst: anytype, comptime s: []const u8) void {
    const w = L(s);
    @memset(dst, 0);
    @memcpy(dst[0..w.len], w);
}
