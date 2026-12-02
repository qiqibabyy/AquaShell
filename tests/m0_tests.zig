const std = @import("std");
const testing = std.testing;

const c = @cImport({
    @cInclude("core/cli.h");
    @cInclude("core/paths.h");
    @cInclude("core/log.h");
    @cInclude("core/config.h");
    @cInclude("core/autostart.h");
    @cInclude("core/recovery.h");
    @cInclude("render/anim.h");
    @cInclude("shell/fullscreen.h");
    @cInclude("shell/hotkeys.h");
    @cInclude("shell/monitors.h");
    @cInclude("shell/virtual_desktop.h");
    @cInclude("shell/tray_layout.h");
    @cInclude("apps/attention.h");
    @cInclude("apps/shortcut_reader.h");
    @cInclude("apps/app_catalog.h");
    @cInclude("apps/window_scan.h");
    @cInclude("apps/dock_actions.h");
    @cInclude("apps/pin_resolve.h");
    @cInclude("search/pinyin.h");
    @cInclude("search/calculator.h");
    @cInclude("search/file_index.h");
    @cInclude("search/spotlight_search.h");
    @cInclude("panels/launchpad_panel.h");
    @cInclude("panels/launchpad_store.h");
    @cInclude("panels/notes_store.h");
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

fn L(comptime s: []const u8) [:0]const u16 {
    return std.unicode.utf8ToUtf16LeStringLiteral(s);
}

test "cli parser recognizes quit, recover, selftest, autostart, and unknown flags" {
    const argv_quit = [_][*:0]const u16{ L("AquaShell.exe"), L("--quit") };
    const parsed_quit = c.as_cli_parse(@intCast(argv_quit.len), @ptrCast(&argv_quit));
    try testing.expect(parsed_quit.quit != 0);
    try testing.expect(parsed_quit.recover == 0);
    try testing.expect(parsed_quit.unknown_arg == 0);

    const argv_recover = [_][*:0]const u16{ L("AquaShell.exe"), L("--RECOVER"), L("--restart-explorer") };
    const parsed_recover = c.as_cli_parse(@intCast(argv_recover.len), @ptrCast(&argv_recover));
    try testing.expect(parsed_recover.recover != 0);
    try testing.expect(parsed_recover.restart_explorer != 0);
    try testing.expect(parsed_recover.unknown_arg == 0);

    const argv_selftest = [_][*:0]const u16{ L("AquaShell.exe"), L("--autostart"), L("--selftest") };
    const parsed_selftest = c.as_cli_parse(@intCast(argv_selftest.len), @ptrCast(&argv_selftest));
    try testing.expect(parsed_selftest.autostart != 0);
    try testing.expect(parsed_selftest.self_test != 0);
    const argv_notes = [_][*:0]const u16{ L("AquaShell.exe"), L("--selftest-notes") };
    const parsed_notes = c.as_cli_parse(@intCast(argv_notes.len), @ptrCast(&argv_notes));
    try testing.expect(parsed_notes.self_test_notes != 0);
    try testing.expect(parsed_notes.self_test == 0);
    try testing.expect(parsed_selftest.unknown_arg == 0);

    const argv_unknown = [_][*:0]const u16{ L("AquaShell.exe"), L("--bogus") };
    const parsed_unknown = c.as_cli_parse(@intCast(argv_unknown.len), @ptrCast(&argv_unknown));
    try testing.expect(parsed_unknown.unknown_arg != 0);
}

test "wifi profile xml escapes names and keys and rejects unsupported security" {
    var net = std.mem.zeroes(c.AsWifiNetwork);
    const ssid = L("Tom & Jerry's");
    @memcpy(net.ssid[0..ssid.len], ssid);
    const raw = "Tom & Jerry's";
    @memcpy(net.ssid_bytes[0..raw.len], raw);
    net.ssid_len = raw.len;
    net.secured = 1;
    net.auth = 7;
    net.cipher = 4;

    var xml: [4096]u16 = undefined;
    try testing.expect(c.as_wifi_build_profile_xml(&net, L("pa<ss>word"), 1, &xml, xml.len) != 0);
    const len = std.mem.indexOfScalar(u16, &xml, 0).?;
    const out = try std.unicode.utf16LeToUtf8Alloc(testing.allocator, xml[0..len]);
    defer testing.allocator.free(out);
    try testing.expect(std.mem.indexOf(u8, out, "<name>Tom &amp; Jerry&apos;s</name>") != null);
    try testing.expect(std.mem.indexOf(u8, out, "<hex>546F6D2026204A6572727927") != null);
    try testing.expect(std.mem.indexOf(u8, out, "<authentication>WPA2PSK</authentication><encryption>AES</encryption>") != null);
    try testing.expect(std.mem.indexOf(u8, out, "<keyMaterial>pa&lt;ss&gt;word</keyMaterial>") != null);
    try testing.expect(std.mem.indexOf(u8, out, "<connectionMode>auto</connectionMode>") != null);

    try testing.expect(c.as_wifi_build_profile_xml(&net, L("short"), 1, &xml, xml.len) == 0);
    net.auth = 6;
    try testing.expect(c.as_wifi_build_profile_xml(&net, L("longenough"), 1, &xml, xml.len) == 0);

    net.secured = 0;
    try testing.expect(c.as_wifi_build_profile_xml(&net, null, 0, &xml, xml.len) != 0);
    const len2 = std.mem.indexOfScalar(u16, &xml, 0).?;
    const out2 = try std.unicode.utf16LeToUtf8Alloc(testing.allocator, xml[0..len2]);
    defer testing.allocator.free(out2);
    try testing.expect(std.mem.indexOf(u8, out2, "<authentication>open</authentication><encryption>none</encryption>") != null);
    try testing.expect(std.mem.indexOf(u8, out2, "sharedKey") == null);
    try testing.expect(std.mem.indexOf(u8, out2, "<connectionMode>manual</connectionMode>") != null);

    try testing.expectEqual(@as(c_int, 4), c.as_wifi_signal_bars(90));
    try testing.expectEqual(@as(c_int, 1), c.as_wifi_signal_bars(10));
    try testing.expectEqual(@as(c_int, 0), c.as_wifi_signal_bars(0));
}

test "dpi scaling handles 100% and 150% DPI accurately" {
    try testing.expectEqual(@as(c_int, 28), c.as_dpi_scale(28, 96));
    try testing.expectEqual(@as(c_int, 42), c.as_dpi_scale(28, 144));
    try testing.expectEqual(@as(c_int, 48), c.as_dpi_scale(48, 96));
    try testing.expectEqual(@as(c_int, 72), c.as_dpi_scale(48, 144));
}

test "native taskbar recovery journal round-trips and rejects corruption" {
    var encoded: [2]c.DWORD = undefined;
    c.as_recovery_encode_journal(0x02, &encoded);

    var decoded: c.DWORD = 99;
    try testing.expect(c.as_recovery_decode_journal(&encoded, @sizeOf(@TypeOf(encoded)), &decoded) != 0);
    try testing.expectEqual(@as(c.DWORD, 0x02), decoded);

    const bad_magic = [2]c.DWORD{ 0xDEADBEEF, 0x01 };
    try testing.expect(c.as_recovery_decode_journal(&bad_magic, @sizeOf(@TypeOf(bad_magic)), &decoded) == 0);

    const bad_flags = [2]c.DWORD{ c.AS_TASKBAR_JOURNAL_MAGIC, 0x100 };
    try testing.expect(c.as_recovery_decode_journal(&bad_flags, @sizeOf(@TypeOf(bad_flags)), &decoded) == 0);
}

test "legacy WPF taskbar-state.json parser extracts original auto-hide state" {
    const json_visible =
        \\{"OriginalAutoHide":false,"OriginalState":2,"SavedAt":"2026-11-30T03:00:00"}
    ;
    var state: c.DWORD = 99;
    try testing.expect(c.as_recovery_parse_wpf_json(json_visible.ptr, json_visible.len, &state) != 0);
    try testing.expectEqual(@as(c.DWORD, 2), state);

    const json_hidden =
        \\{"OriginalAutoHide": true, "OriginalState": 2}
    ;
    try testing.expect(c.as_recovery_parse_wpf_json(json_hidden.ptr, json_hidden.len, &state) != 0);
    try testing.expectEqual(@as(c.DWORD, 3), state);
}

test "hideSystemTaskbar config sniff defaults to true and respects false" {
    const cfg_false =
        \\{ "general": { "hideSystemTaskbar": false } }
    ;
    try testing.expect(c.as_recovery_parse_hide_taskbar_config(cfg_false.ptr, cfg_false.len) == 0);

    const cfg_true =
        \\{ "general": { "hideSystemTaskbar": true } }
    ;
    try testing.expect(c.as_recovery_parse_hide_taskbar_config(cfg_true.ptr, cfg_true.len) != 0);

    const cfg_empty = "{}";
    try testing.expect(c.as_recovery_parse_hide_taskbar_config(cfg_empty.ptr, cfg_empty.len) != 0);
}

test "fullscreen rect coverage distinguishes full-screen game from work-area window" {
    const mon = c.RECT{ .left = 0, .top = 0, .right = 2560, .bottom = 1600 };
    const exact_fs = c.RECT{ .left = 0, .top = 0, .right = 2560, .bottom = 1600 };
    const slight_round = c.RECT{ .left = 1, .top = 1, .right = 2559, .bottom = 1599 };
    const work_area_win = c.RECT{ .left = 0, .top = 42, .right = 2560, .bottom = 1528 };
    const windowed_game = c.RECT{ .left = 320, .top = 200, .right = 2240, .bottom = 1400 };

    try testing.expect(c.as_fullscreen_rect_covers_monitor(exact_fs, mon) != 0);
    try testing.expect(c.as_fullscreen_rect_covers_monitor(slight_round, mon) != 0);
    try testing.expect(c.as_fullscreen_rect_covers_monitor(work_area_win, mon) == 0);
    try testing.expect(c.as_fullscreen_rect_covers_monitor(windowed_game, mon) == 0);
}

test "cubic-bezier(0.22, 1, 0.36, 1) ease curve is monotonic and hits endpoints" {
    try testing.expectEqual(@as(f32, 0.0), c.as_anim_shell_ease(0.0));
    try testing.expectEqual(@as(f32, 1.0), c.as_anim_shell_ease(1.0));

    var prev: f32 = 0.0;
    var step: usize = 1;
    while (step <= 20) : (step += 1) {
        const t: f32 = @as(f32, @floatFromInt(step)) / 20.0;
        const y = c.as_anim_shell_ease(t);
        try testing.expect(y >= prev);
        prev = y;
    }
    try testing.expect(c.as_anim_shell_ease(0.25) > 0.5);
}

test "frame-rate-independent follower matches 60 Hz and 120 Hz trajectories and snaps when disabled" {
    var moving_disabled: c.BOOL = 0;
    const snapped = c.as_anim_exp_follow(1.0, 1.8, 0.00833, 0.026, 0, &moving_disabled);
    try testing.expectEqual(@as(f32, 1.8), snapped);
    try testing.expectEqual(@as(c.BOOL, 0), moving_disabled);

    var s60: f32 = 1.0;
    var s120: f32 = 1.0;
    var m60: c.BOOL = 0;
    var m120: c.BOOL = 0;
    var i: usize = 0;
    while (i < 6) : (i += 1) {
        m60 = 0;
        s60 = c.as_anim_exp_follow(s60, 1.8, 1.0 / 60.0, 0.030, 1, &m60);
    }
    i = 0;
    while (i < 12) : (i += 1) {
        m120 = 0;
        s120 = c.as_anim_exp_follow(s120, 1.8, 1.0 / 120.0, 0.030, 1, &m120);
    }
    // After 100 ms total elapsed time, 60 Hz (6 frames) and 120 Hz (12 frames) converge within 0.005
    try testing.expect(@abs(s60 - s120) < 0.005);
    try testing.expect(s120 > 1.75);
}

test "WCAG contrast ratio meets R-AC5 (>= 4.5:1) for both dark and light fallback surfaces" {
    const dark_fg = c.as_rgba(238, 238, 240, 255);
    const dark_bg = c.as_rgba(29, 29, 31, 240);
    const light_fg = c.as_rgba(20, 20, 22, 255);
    const light_bg = c.as_rgba(245, 245, 247, 244);

    try testing.expect(c.as_color_contrast_ratio(dark_fg, dark_bg) >= 10.0);
    try testing.expect(c.as_color_contrast_ratio(light_fg, light_bg) >= 10.0);
}

test "cli parser accepts --watchdog <pid> and rejects missing pid" {
    const argv_wd = [_][*:0]const u16{ L("AquaShell.exe"), L("--watchdog"), L("12345") };
    const parsed_wd = c.as_cli_parse(@intCast(argv_wd.len), @ptrCast(&argv_wd));
    try testing.expect(parsed_wd.watchdog != 0);
    try testing.expectEqual(@as(c.DWORD, 12345), parsed_wd.watchdog_pid);
    try testing.expect(parsed_wd.unknown_arg == 0);

    const argv_bad = [_][*:0]const u16{ L("AquaShell.exe"), L("--watchdog") };
    const parsed_bad = c.as_cli_parse(@intCast(argv_bad.len), @ptrCast(&argv_bad));
    try testing.expect(parsed_bad.watchdog == 0);
    try testing.expect(parsed_bad.unknown_arg != 0);
}

test "config.json parser supports comments, trailing commas, clamping, and preserves unknown root fields" {
    const sample =
        \\{
        \\  // user hand-edited config with comments & trailing commas
        \\  "schemaVersion": 1,
        \\  "general": {
        \\    "theme": "dark",
        \\    "startOnBoot": true,
        \\    "disableAnimations": true,
        \\    "futureGeneralFlag": 42,
        \\  },
        \\  "dock": {
        \\    "iconSize": 99,
        \\    "magnificationMaxScale": 5.5,
        \\    "magnificationRange": 0,
        \\    "autoHide": true,
        \\    "monitor": "cursor",
        \\  },
        \\  "menuBar": {
        \\    "height": 12,
        \\    "showSeconds": true,
        \\  },
        \\  "launchpad": { "columns": 99, "rows": 1 },
        \\  "spotlight": { "searchDepth": 99, "maxIndexEntries": 50 },
        \\  "customPluginBlock": { "enabled": true, "tags": ["a", "b"] }
        \\}
    ;

    var cfg: c.AsConfig = undefined;
    try testing.expect(c.as_config_parse_json(sample.ptr, sample.len, &cfg) != 0);
    try testing.expectEqual(@as(c_uint, c.AS_THEME_DARK), cfg.general.theme);
    try testing.expect(cfg.general.start_on_boot != 0);
    try testing.expect(cfg.general.disable_animations != 0);
    try testing.expectEqual(@as(c_int, 96), cfg.dock.icon_size);
    try testing.expectEqual(@as(f64, 2.5), cfg.dock.magnification_max_scale);
    try testing.expectEqual(@as(c_int, 1), cfg.dock.magnification_range);
    try testing.expect(cfg.dock.auto_hide != 0);
    try testing.expectEqual(@as(c_uint, c.AS_MONITOR_CURSOR), cfg.dock.monitor);
    try testing.expectEqual(@as(c_int, 24), cfg.menu_bar.height);
    try testing.expect(cfg.menu_bar.show_seconds != 0);
    try testing.expectEqual(@as(c_int, 10), cfg.launchpad.columns);
    try testing.expectEqual(@as(c_int, 2), cfg.launchpad.rows);
    try testing.expectEqual(@as(c_int, 8), cfg.spotlight.search_depth);
    try testing.expectEqual(@as(c_int, 1000), cfg.spotlight.max_index_entries);

    var serialized: [16384]u8 = undefined;
    const written = c.as_config_serialize_json(&cfg, &serialized, serialized.len);
    try testing.expect(written > 100 and written < serialized.len);
    const out_slice = serialized[0..written];
    try testing.expect(std.mem.indexOf(u8, out_slice, "\"customPluginBlock\"") != null);

    var reparsed: c.AsConfig = undefined;
    try testing.expect(c.as_config_parse_json(out_slice.ptr, out_slice.len, &reparsed) != 0);
    try testing.expectEqual(@as(c_uint, c.AS_THEME_DARK), reparsed.general.theme);
    try testing.expect(reparsed.dock.auto_hide != 0);
}

test "recent app list deduplicates, promotes to front, and caps at 20" {
    var cfg: c.AsConfig = undefined;
    c.as_config_init_defaults(&cfg);

    var i: usize = 0;
    while (i < 25) : (i += 1) {
        var buf: [32]u8 = undefined;
        const s = try std.fmt.bufPrint(&buf, "app.item.{d}", .{i});
        var wbuf: [32:0]u16 = undefined;
        const wlen = try std.unicode.utf8ToUtf16Le(&wbuf, s);
        wbuf[wlen] = 0;
        _ = c.as_config_recent_push(&cfg, &wbuf);
    }
    try testing.expectEqual(@as(c_int, 20), cfg.recent.count);
    // Pushing the same top item again returns FALSE (no dirty write)
    try testing.expect(c.as_config_recent_push(&cfg, L("app.item.24")) == 0);
    // Pushing an older item promotes it without growing past 20
    try testing.expect(c.as_config_recent_push(&cfg, L("app.item.10")) != 0);
    try testing.expectEqual(@as(c_int, 20), cfg.recent.count);
}

test "log redaction masks Windows user profile paths" {
    var out: [256]u8 = undefined;
    const raw = "Error reading C:\\Users\\dongrui\\AppData\\Roaming\\AquaShell\\config.json and D:/Users/Alice/test.lnk";
    c.as_log_redact_utf8(raw, &out, out.len);
    const s = std.mem.sliceTo(&out, 0);
    try testing.expect(std.mem.indexOf(u8, s, "dongrui") == null);
    try testing.expect(std.mem.indexOf(u8, s, "Alice") == null);
    try testing.expect(std.mem.indexOf(u8, s, "%USERPROFILE%") != null);
}

test "autostart command quotes executable path and appends --autostart" {
    var cmd: [260]u16 = undefined;
    try testing.expect(c.as_autostart_build_command(L("C:\\Program Files\\AquaShell\\AquaShell.exe"), &cmd, cmd.len) != 0);
    const expected = L("\"C:\\Program Files\\AquaShell\\AquaShell.exe\" --autostart");
    try testing.expectEqualSlices(u16, expected, std.mem.sliceTo(&cmd, 0));
}

test "catalog junk filter rejects uninstallers, help shortcuts, URLs, and non-executables" {
    try testing.expect(c.as_catalog_is_junk(L("Uninstall Foo"), L("C:\\Program Files\\Foo\\unins000.exe")) != 0);
    try testing.expect(c.as_catalog_is_junk(L("卸载微信"), L("C:\\Program Files\\WeChat\\Uninstall.exe")) != 0);
    try testing.expect(c.as_catalog_is_junk(L("Visit Website"), L("https://example.com")) != 0);
    try testing.expect(c.as_catalog_is_junk(L("Readme"), L("C:\\Program Files\\Foo\\readme.txt")) != 0);

    try testing.expect(c.as_catalog_is_junk(L("记事本"), L("C:\\Windows\\System32\\notepad.exe")) == 0);
    try testing.expect(c.as_catalog_is_junk(L("Microsoft Edge"), L("C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe")) == 0);
    try testing.expect(c.as_catalog_is_junk(L("Windows 设置"), L("shell:AppsFolder\\windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel")) == 0);
}

test "catalog command parser extracts quoted and unquoted executable paths" {
    var out: [260]u16 = undefined;
    try testing.expect(c.as_catalog_extract_exe_from_command(
        L("\"C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe\" --single-argument %1"),
        &out,
        out.len,
    ) != 0);
    try testing.expectEqualSlices(
        u16,
        L("C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe"),
        std.mem.sliceTo(&out, 0),
    );

    var out_unquoted: [260]u16 = undefined;
    try testing.expect(c.as_catalog_extract_exe_from_command(
        L("C:\\Windows\\System32\\notepad.exe %1"),
        &out_unquoted,
        out_unquoted.len,
    ) != 0);
    try testing.expectEqualSlices(
        u16,
        L("C:\\Windows\\System32\\notepad.exe"),
        std.mem.sliceTo(&out_unquoted, 0),
    );
}

test "catalog pin builder omits redundant args for .lnk targets and preserves exe args" {
    var entry: c.AsAppEntry = std.mem.zeroes(c.AsAppEntry);
    var pin: c.AsPinnedApp = undefined;

    @memcpy(entry.id[0..8], L("lnk:test"));
    @memcpy(entry.name[0..4], L("Edge"));
    @memcpy(entry.kind[0..3], L("lnk"));
    @memcpy(entry.launch_target[0..12], L("C:\\Edge.lnk\x00")[0..12]);
    @memcpy(entry.args[0..9], L("--profile"));
    @memcpy(entry.icon_source[0..12], L("C:\\Edge.lnk\x00")[0..12]);

    c.as_catalog_pin_from_entry(&entry, &pin);
    try testing.expectEqual(@as(u16, 0), pin.args[0]);

    entry.kind = std.mem.zeroes(@TypeOf(entry.kind));
    @memcpy(entry.kind[0..3], L("exe"));
    entry.launch_target = std.mem.zeroes(@TypeOf(entry.launch_target));
    @memcpy(entry.launch_target[0..12], L("C:\\Edge.exe\x00")[0..12]);
    c.as_catalog_pin_from_entry(&entry, &pin);
    try testing.expect(pin.args[0] != 0);
}

test "catalog known-folder prefix resolver expands System32 GUID" {
    var out: [260]u16 = undefined;
    try testing.expect(c.as_catalog_resolve_known_folder_prefix(
        L("{1AC14E77-02E7-4E5D-B744-2EB1AE5198B7}\\notepad.exe"),
        &out,
        out.len,
    ) != 0);
    const resolved = std.mem.sliceTo(&out, 0);
    try testing.expect(resolved.len > 15);
}

test "cloaked window policy preserves windows on other virtual desktops" {
    // Uncloaked window is always kept
    try testing.expect(c.as_apps_should_keep_cloaked_window(0, 0, 1, 1) != 0);
    // Cloaked window on the current virtual desktop (suspended background UWP/shell host) is excluded
    try testing.expect(c.as_apps_should_keep_cloaked_window(2, 1, 0, 1) == 0);
    // Cloaked window with a valid non-empty desktop GUID on ANOTHER virtual desktop is kept!
    try testing.expect(c.as_apps_should_keep_cloaked_window(2, 1, 0, 0) != 0);
    // Cloaked window with empty desktop GUID is excluded
    try testing.expect(c.as_apps_should_keep_cloaked_window(2, 1, 1, 0) == 0);
}

test "PE version reader extracts friendly FileDescription from system executable" {
    var friendly: [128]u16 = undefined;
    c.as_shortcut_friendly_exe_name(L("C:\\Windows\\explorer.exe"), &friendly, friendly.len);
    const s = std.mem.sliceTo(&friendly, 0);
    try testing.expect(s.len > 0);
}

test "multi-window dock click cycles within 400 ms and resets after timeout or app switch" {
    var st: c.AsDockClickState = std.mem.zeroes(c.AsDockClickState);
    try testing.expectEqual(@as(c_int, 0), c.as_dock_click_select_window(&st, L("pin:app.a"), 3, 1000));
    try testing.expectEqual(@as(c_int, 1), c.as_dock_click_select_window(&st, L("pin:app.a"), 3, 1250));
    try testing.expectEqual(@as(c_int, 2), c.as_dock_click_select_window(&st, L("pin:app.a"), 3, 1500));
    try testing.expectEqual(@as(c_int, 0), c.as_dock_click_select_window(&st, L("pin:app.a"), 3, 1750));
    // After >= 400 ms gap, resets to 0
    try testing.expectEqual(@as(c_int, 0), c.as_dock_click_select_window(&st, L("pin:app.a"), 3, 2200));
    // Rapid switch to another app resets to 0
    try testing.expectEqual(@as(c_int, 0), c.as_dock_click_select_window(&st, L("pin:app.b"), 2, 2300));
    try testing.expectEqual(@as(c_int, 1), c.as_dock_click_select_window(&st, L("pin:app.b"), 2, 2450));
}

test "explorer path detection protects Windows shell from quit action (A-AC7)" {
    try testing.expect(c.as_apps_is_explorer_path(L("C:\\Windows\\explorer.exe")) != 0);
    try testing.expect(c.as_apps_is_explorer_path(L("EXPLORER.EXE")) != 0);
    try testing.expect(c.as_apps_is_explorer_path(L("C:\\Windows\\System32\\notepad.exe")) == 0);
    try testing.expect(c.as_apps_is_explorer_path(L("")) == 0);
}

test "dock file drop accepts any classifiable path and never asks for MOVE (A1)" {
    try testing.expect(c.as_dock_drop_is_droppable_path(L("C:\\Tools\\app.exe")) != 0);
    try testing.expect(c.as_dock_drop_is_droppable_path(L("C:\\Users\\test\\Desktop\\Edge.LNK")) != 0);
    try testing.expect(c.as_dock_drop_is_droppable_path(L("C:\\Users\\test\\Desktop\\Site.URL")) != 0);
    try testing.expect(c.as_dock_drop_is_droppable_path(L("C:\\Tools\\Portal.AppRef-ms")) != 0);
    try testing.expect(c.as_dock_drop_is_droppable_path(L("C:\\Users\\test\\notes.txt")) != 0);
    try testing.expect(c.as_dock_drop_is_droppable_path(L("C:\\Users\\test\\pic.png")) != 0);
    try testing.expect(c.as_dock_drop_is_droppable_path(L("")) == 0);

    const link: c.DWORD = c.DROPEFFECT_LINK;
    const copy: c.DWORD = c.DROPEFFECT_COPY;
    const move: c.DWORD = c.DROPEFFECT_MOVE;
    try testing.expectEqual(link, c.as_dock_drop_pick_effect(link | copy | move));
    try testing.expectEqual(copy, c.as_dock_drop_pick_effect(copy | move));
    try testing.expectEqual(@as(c.DWORD, 0), c.as_dock_drop_pick_effect(move));
    try testing.expectEqual(@as(c.DWORD, 0), c.as_dock_drop_pick_effect(0));
}

fn pinClass(v: anytype) c_int {
    return @intCast(v);
}

fn setWide(dst: anytype, comptime s: []const u8) void {
    const w = L(s);
    @memset(dst, 0);
    @memcpy(dst[0..w.len], w);
}

test "pin_resolve classifies paths and picks the Dock zone (A1)" {
    try testing.expectEqual(c.AS_PIN_CLASS_APP, pinClass(c.as_pin_class_for_path(L("C:\\Tools\\app.EXE"), 0)));
    try testing.expectEqual(c.AS_PIN_CLASS_APP, pinClass(c.as_pin_class_for_path(L("C:\\Desk\\Word.lnk"), 0)));
    try testing.expectEqual(c.AS_PIN_CLASS_APP, pinClass(c.as_pin_class_for_path(L("C:\\Tools\\build.bat"), 0)));
    try testing.expectEqual(c.AS_PIN_CLASS_APP, pinClass(c.as_pin_class_for_path(L("C:\\Tools\\fix.ps1"), 0)));
    try testing.expectEqual(c.AS_PIN_CLASS_DOCUMENT, pinClass(c.as_pin_class_for_path(L("C:\\Docs\\paper.pdf"), 0)));
    try testing.expectEqual(c.AS_PIN_CLASS_DOCUMENT, pinClass(c.as_pin_class_for_path(L("C:\\Docs\\no_extension"), 0)));
    try testing.expectEqual(c.AS_PIN_CLASS_URL, pinClass(c.as_pin_class_for_path(L("C:\\Desk\\Bing.url"), 0)));
    try testing.expectEqual(c.AS_PIN_CLASS_FOLDER, pinClass(c.as_pin_class_for_path(L("C:\\Docs\\a.b"), 1)));
    try testing.expectEqual(c.AS_PIN_CLASS_UNSUPPORTED, pinClass(c.as_pin_class_for_path(L(""), 0)));

    try testing.expect(c.as_pin_class_uses_files_zone(c.AS_PIN_CLASS_DOCUMENT) != 0);
    try testing.expect(c.as_pin_class_uses_files_zone(c.AS_PIN_CLASS_FOLDER) != 0);
    try testing.expect(c.as_pin_class_uses_files_zone(c.AS_PIN_CLASS_URL) != 0);
    try testing.expect(c.as_pin_class_uses_files_zone(c.AS_PIN_CLASS_APP) == 0);

    var pin = std.mem.zeroes(c.AsPinnedApp);
    pin.show_in_launchpad = 1;
    c.as_pin_set_zone(&pin, c.AS_PIN_CLASS_DOCUMENT);
    try testing.expect(c.as_pin_is_files_zone(&pin) != 0);
    try testing.expectEqual(@as(c.BOOL, 0), pin.show_in_launchpad);
    c.as_pin_set_zone(&pin, c.AS_PIN_CLASS_APP);
    try testing.expect(c.as_pin_is_files_zone(&pin) == 0);
    try testing.expectEqualSlices(u16, L("apps"), std.mem.sliceTo(&pin.zone, 0));
}

test "pin_resolve normalizes URLs and builds identities for dedup (A1)" {
    var out: [512]u16 = undefined;
    try testing.expect(c.as_pin_normalize_url(L("  HTTPS://user@WWW.Example.COM/Path/#frag "), &out, out.len) != 0);
    try testing.expectEqualSlices(u16, L("https://example.com/Path"), std.mem.sliceTo(&out, 0));
    try testing.expect(c.as_pin_normalize_url(L("mailto:A@B.com"), &out, out.len) != 0);
    try testing.expectEqualSlices(u16, L("mailto:a@b.com"), std.mem.sliceTo(&out, 0));
    try testing.expect(c.as_pin_normalize_url(L("C:\\Windows"), &out, out.len) == 0);
    try testing.expect(c.as_pin_url_host(L("https://www.example.com:8080/x"), &out, out.len) != 0);
    try testing.expectEqualSlices(u16, L("example.com"), std.mem.sliceTo(&out, 0));

    var cand: c.AsPinCandidate = undefined;
    try testing.expect(c.as_pin_build_url_candidate(L("https://www.bing.com/"), L("Bing.url"), &cand) != 0);
    try testing.expectEqual(c.AS_PIN_CLASS_URL, pinClass(cand.cls));
    try testing.expectEqualSlices(u16, L("url"), std.mem.sliceTo(&cand.pin.kind, 0));
    try testing.expectEqualSlices(u16, L("Bing"), std.mem.sliceTo(&cand.pin.name, 0));
    try testing.expectEqualSlices(u16, L("url:https://bing.com"), std.mem.sliceTo(&cand.identity, 0));
    try testing.expect(c.as_pin_is_files_zone(&cand.pin) != 0);
    try testing.expect(c.as_pin_candidate_can_open_with(&cand) != 0);
    try testing.expect(c.as_pin_build_url_candidate(L("https://www.bing.com/"), null, &cand) != 0);
    try testing.expectEqualSlices(u16, L("bing.com"), std.mem.sliceTo(&cand.pin.name, 0));
    try testing.expect(c.as_pin_build_url_candidate(L("C:\\Users\\a.txt"), null, &cand) == 0);

    var p = std.mem.zeroes(c.AsPinnedApp);
    setWide(&p.kind, "exe");
    setWide(&p.target, "C:\\Tools\\App.EXE");
    c.as_pin_identity_for_pin(&p, &out, out.len);
    try testing.expectEqualSlices(u16, L("exe:c:\\tools\\app.exe"), std.mem.sliceTo(&out, 0));
    setWide(&p.kind, "uwp");
    setWide(&p.target, "shell:AppsFolder\\Microsoft.WindowsCalculator_8wekyb3d8bbwe!App");
    c.as_pin_identity_for_pin(&p, &out, out.len);
    try testing.expectEqualSlices(u16, L("aumid:microsoft.windowscalculator_8wekyb3d8bbwe!app"), std.mem.sliceTo(&out, 0));
    setWide(&p.kind, "shellitem");
    setWide(&p.target, "::{20D04FE0-3AEA-1069-A2D8-08002B30309D}");
    c.as_pin_identity_for_pin(&p, &out, out.len);
    try testing.expectEqualSlices(u16, L("pidl:::{20d04fe0-3aea-1069-a2d8-08002b30309d}"), std.mem.sliceTo(&out, 0));
    setWide(&p.kind, "document");
    setWide(&p.target, "D:\\Docs\\Plan.PDF");
    c.as_pin_identity_for_pin(&p, &out, out.len);
    try testing.expectEqualSlices(u16, L("file:d:\\docs\\plan.pdf"), std.mem.sliceTo(&out, 0));
}

test "pin zones map to config indexes and duplicates are found by identity (A1)" {
    const alloc = testing.allocator;
    const cfg = try alloc.create(c.AsConfig);
    defer alloc.destroy(cfg);
    c.as_config_init_defaults(cfg);
    cfg.dock.pinned_count = 0;

    try testing.expectEqual(@as(c_int, 0), c.as_pins_zone_insert_index(cfg, 0, 0));
    try testing.expectEqual(@as(c_int, 0), c.as_pins_zone_insert_index(cfg, 1, 0));

    var a = std.mem.zeroes(c.AsPinnedApp);
    setWide(&a.id, "a");
    setWide(&a.kind, "exe");
    setWide(&a.target, "C:\\Tools\\a.exe");
    c.as_pin_set_zone(&a, c.AS_PIN_CLASS_APP);
    var f = std.mem.zeroes(c.AsPinnedApp);
    setWide(&f.id, "f");
    setWide(&f.kind, "url");
    setWide(&f.target, "https://bing.com");
    c.as_pin_set_zone(&f, c.AS_PIN_CLASS_URL);

    try testing.expect(c.as_pins_insert(cfg, &f, -1) != 0);
    // Only a files-zone pin exists: apps zone index 0 goes before it
    try testing.expectEqual(@as(c_int, 0), c.as_pins_zone_insert_index(cfg, 0, 0));
    try testing.expect(c.as_pins_insert(cfg, &a, c.as_pins_zone_insert_index(cfg, 0, 0)) != 0);
    var b = a;
    setWide(&b.id, "b");
    setWide(&b.target, "C:\\Tools\\b.exe");
    try testing.expect(c.as_pins_insert(cfg, &b, -1) != 0);
    // Config order is now a, f, b
    try testing.expectEqual(@as(c_int, 2), c.as_pins_zone_count(cfg, 0));
    try testing.expectEqual(@as(c_int, 1), c.as_pins_zone_count(cfg, 1));
    try testing.expectEqual(@as(c_int, 0), c.as_pins_zone_insert_index(cfg, 0, 0));
    try testing.expectEqual(@as(c_int, 2), c.as_pins_zone_insert_index(cfg, 0, 1));
    try testing.expectEqual(@as(c_int, 3), c.as_pins_zone_insert_index(cfg, 0, 2));
    try testing.expectEqual(@as(c_int, 1), c.as_pins_zone_insert_index(cfg, 1, 0));
    try testing.expectEqual(@as(c_int, 2), c.as_pins_zone_insert_index(cfg, 1, 1));

    var cand: c.AsPinCandidate = undefined;
    try testing.expect(c.as_pin_build_url_candidate(L("https://www.Bing.com/#top"), null, &cand) != 0);
    try testing.expectEqual(@as(c_int, 1), c.as_pin_find_duplicate(cfg, &cand));
    try testing.expect(c.as_pin_build_url_candidate(L("https://cn.bing.com/"), null, &cand) != 0);
    try testing.expectEqual(@as(c_int, -1), c.as_pin_find_duplicate(cfg, &cand));
    cand = std.mem.zeroes(c.AsPinCandidate);
    setWide(&cand.pin.id, "file:c:\\desk\\b.lnk");
    setWide(&cand.identity, "exe:c:\\tools\\b.exe");
    try testing.expectEqual(@as(c_int, 2), c.as_pin_find_duplicate(cfg, &cand));
}

test "config keeps the pin zone field through a JSON round-trip (A1)" {
    const alloc = testing.allocator;
    const cfg = try alloc.create(c.AsConfig);
    defer alloc.destroy(cfg);
    const reparsed = try alloc.create(c.AsConfig);
    defer alloc.destroy(reparsed);
    const sample =
        \\{ "dock": { "pinned": [
        \\  { "id": "doc", "name": "Plan", "kind": "document", "target": "D:\\Docs\\plan.pdf", "zone": "FILES" },
        \\  { "id": "app", "name": "App", "kind": "exe", "target": "C:\\Tools\\a.exe", "zone": "bogus" },
        \\  { "id": "old", "name": "Old", "kind": "exe", "target": "C:\\Tools\\o.exe" }
        \\] } }
    ;
    try testing.expect(c.as_config_parse_json(sample.ptr, sample.len, cfg) != 0);
    try testing.expectEqual(@as(c_int, 3), cfg.dock.pinned_count);
    try testing.expectEqualSlices(u16, L("files"), std.mem.sliceTo(&cfg.dock.pinned[0].zone, 0));
    try testing.expectEqualSlices(u16, L("apps"), std.mem.sliceTo(&cfg.dock.pinned[1].zone, 0));
    try testing.expectEqualSlices(u16, L("apps"), std.mem.sliceTo(&cfg.dock.pinned[2].zone, 0));

    const needed = c.as_config_serialize_json(cfg, null, 0);
    const out = try alloc.alloc(u8, needed + 16);
    defer alloc.free(out);
    const written = c.as_config_serialize_json(cfg, out.ptr, out.len);
    try testing.expect(written > 0);
    try testing.expect(c.as_config_parse_json(out.ptr, written, reparsed) != 0);
    try testing.expectEqual(@as(c_int, 3), reparsed.dock.pinned_count);
    try testing.expectEqualSlices(u16, L("files"), std.mem.sliceTo(&reparsed.dock.pinned[0].zone, 0));
    try testing.expectEqualSlices(u16, L("document"), std.mem.sliceTo(&reparsed.dock.pinned[0].kind, 0));
    try testing.expectEqualSlices(u16, L("apps"), std.mem.sliceTo(&reparsed.dock.pinned[1].zone, 0));
}

test "Dock drop collects Shell items, file paths and web addresses without touching sources (A1)" {
    const alloc = testing.allocator;
    const hr = c.CoInitializeEx(null, c.COINIT_APARTMENTTHREADED);
    defer if (hr >= 0) c.CoUninitialize();

    const temp = try std.process.getEnvVarOwned(alloc, "TEMP");
    defer alloc.free(temp);
    const root = try std.fmt.allocPrint(alloc, "{s}\\aquashell-a1-{d}", .{ temp, std.time.milliTimestamp() });
    defer alloc.free(root);
    try std.fs.cwd().makePath(root);
    defer std.fs.cwd().deleteTree(root) catch {};
    var dir = try std.fs.cwd().openDir(root, .{});
    defer dir.close();
    try dir.writeFile(.{ .sub_path = "notes.txt", .data = "hello" });
    try dir.writeFile(.{ .sub_path = "run.bat", .data = "@echo off\r\n" });
    try dir.writeFile(.{ .sub_path = "Example.url", .data = "[InternetShortcut]\r\nURL=https://www.example.com/docs/\r\n" });
    try dir.makeDir("Folder");

    const names = [_][]const u8{ "notes.txt", "run.bat", "Example.url", "Folder" };
    var wide: [names.len][:0]u16 = undefined;
    var ptrs: [names.len][*:0]const u16 = undefined;
    for (names, 0..) |name, i| {
        const full = try std.fmt.allocPrint(alloc, "{s}\\{s}", .{ root, name });
        defer alloc.free(full);
        wide[i] = try std.unicode.utf8ToUtf16LeAllocZ(alloc, full);
        ptrs[i] = wide[i].ptr;
    }
    defer for (wide) |w| alloc.free(w);

    const cands = try alloc.alloc(c.AsPinCandidate, 16);
    defer alloc.free(cands);

    const shell_obj = c.as_dock_drop_make_test_object(0, @ptrCast(&ptrs), names.len, null);
    try testing.expect(shell_obj != null);
    try testing.expectEqual(@as(c_int, 4), c.as_dock_drop_collect(shell_obj, cands.ptr, 16));
    c.as_dock_drop_release_object(shell_obj);
    try testing.expectEqual(c.AS_PIN_CLASS_DOCUMENT, pinClass(cands[0].cls));
    try testing.expect(c.as_pin_is_files_zone(&cands[0].pin) != 0);
    try testing.expect(c.as_pin_candidate_can_open_with(&cands[0]) != 0);
    try testing.expectEqual(c.AS_PIN_CLASS_APP, pinClass(cands[1].cls));
    try testing.expect(c.as_pin_is_files_zone(&cands[1].pin) == 0);
    try testing.expectEqual(c.AS_PIN_CLASS_URL, pinClass(cands[2].cls));
    try testing.expectEqualSlices(u16, L("url:https://example.com/docs"), std.mem.sliceTo(&cands[2].identity, 0));
    try testing.expectEqual(c.AS_PIN_CLASS_FOLDER, pinClass(cands[3].cls));
    try testing.expect(c.as_pin_is_files_zone(&cands[3].pin) != 0);

    const hdrop_obj = c.as_dock_drop_make_test_object(1, @ptrCast(&ptrs), 1, null);
    try testing.expect(hdrop_obj != null);
    try testing.expectEqual(@as(c_int, 1), c.as_dock_drop_collect(hdrop_obj, cands.ptr, 16));
    c.as_dock_drop_release_object(hdrop_obj);
    try testing.expectEqual(c.AS_PIN_CLASS_DOCUMENT, pinClass(cands[0].cls));
    try testing.expectEqualSlices(u16, wide[0], std.mem.sliceTo(&cands[0].pin.target, 0));

    const url_items = [_][*:0]const u16{L("https://www.Example.com/a#b")};
    const url_obj = c.as_dock_drop_make_test_object(2, @ptrCast(&url_items), 1, L("Example Domain"));
    try testing.expect(url_obj != null);
    try testing.expectEqual(@as(c_int, 1), c.as_dock_drop_collect(url_obj, cands.ptr, 16));
    c.as_dock_drop_release_object(url_obj);
    try testing.expectEqual(c.AS_PIN_CLASS_URL, pinClass(cands[0].cls));
    try testing.expectEqualSlices(u16, L("Example Domain"), std.mem.sliceTo(&cands[0].pin.name, 0));
    try testing.expectEqualSlices(u16, L("url:https://example.com/a"), std.mem.sliceTo(&cands[0].identity, 0));

    const this_pc = [_][*:0]const u16{L("::{20D04FE0-3AEA-1069-A2D8-08002B30309D}")};
    const pc_obj = c.as_dock_drop_make_test_object(0, @ptrCast(&this_pc), 1, null);
    try testing.expect(pc_obj != null);
    try testing.expectEqual(@as(c_int, 1), c.as_dock_drop_collect(pc_obj, cands.ptr, 16));
    c.as_dock_drop_release_object(pc_obj);
    try testing.expectEqual(c.AS_PIN_CLASS_FOLDER, pinClass(cands[0].cls));
    try testing.expectEqualSlices(u16, L("shellitem"), std.mem.sliceTo(&cands[0].pin.kind, 0));
    try testing.expect(c.as_pin_is_files_zone(&cands[0].pin) != 0);

    // Dropping never moves or deletes the user's files
    for (names) |name| try dir.access(name, .{});
}

test "pinned URL and program shortcuts survive deletion of their sources" {
    const alloc = testing.allocator;
    const temp = try std.process.getEnvVarOwned(alloc, "TEMP");
    defer alloc.free(temp);
    const root = try std.fmt.allocPrint(alloc, "{s}\\aquashell-pin-copy-{d}", .{ temp, std.time.milliTimestamp() });
    defer alloc.free(root);
    try std.fs.cwd().makePath(root);
    defer std.fs.cwd().deleteTree(root) catch {};
    const root_w = try std.unicode.utf8ToUtf16LeAllocZ(alloc, root);
    defer alloc.free(root_w);
    var old_data_dir: [c.AS_PATH_CAP]u16 = undefined;
    const old_len = c.GetEnvironmentVariableW(L("AQUASHELL_DATA_DIR"), &old_data_dir, old_data_dir.len);
    try testing.expect(old_len < old_data_dir.len);
    try testing.expect(c.SetEnvironmentVariableW(L("AQUASHELL_DATA_DIR"), root_w) != 0);
    defer _ = c.SetEnvironmentVariableW(L("AQUASHELL_DATA_DIR"), if (old_len > 0) &old_data_dir else null);

    const hr = c.CoInitializeEx(null, c.COINIT_APARTMENTTHREADED);
    defer if (hr >= 0) c.CoUninitialize();
    const source = try std.fmt.allocPrint(alloc, "{s}\\Example.url", .{root});
    defer alloc.free(source);
    const wide_source = try std.unicode.utf8ToUtf16LeAllocZ(alloc, source);
    defer alloc.free(wide_source);
    const contents = "[InternetShortcut]\r\nURL=https://www.example.com/\r\n";
    try std.fs.cwd().writeFile(.{ .sub_path = source, .data = contents });

    var candidate: c.AsPinCandidate = undefined;
    try testing.expect(c.as_pin_resolve_parsing_name(wide_source, &candidate) != 0);
    const cfg = try alloc.create(c.AsConfig);
    defer alloc.destroy(cfg);
    c.as_config_init_defaults(cfg);
    cfg.dock.pinned_count = 0;
    try testing.expect(c.as_pins_insert(cfg, &candidate.pin, -1) != 0);
    try std.fs.cwd().deleteFile(source);
    const pin = &cfg.dock.pinned[0];
    try testing.expect(c.as_apps_target_exists(pin) != 0);
    try testing.expectEqualSlices(u16, std.mem.sliceTo(&candidate.pin.id, 0), std.mem.sliceTo(&pin.id, 0));
    const own_path = try std.unicode.utf16LeToUtf8Alloc(alloc, std.mem.sliceTo(&pin.target, 0));
    defer alloc.free(own_path);
    const copied = try std.fs.cwd().readFileAlloc(alloc, own_path, 1024);
    defer alloc.free(copied);
    try testing.expectEqualStrings(contents, copied);

    const shortcut_path = try std.fmt.allocPrint(alloc, "{s}\\Program.lnk", .{root});
    defer alloc.free(shortcut_path);
    const shortcut_path_wide = try std.unicode.utf8ToUtf16LeAllocZ(alloc, shortcut_path);
    defer alloc.free(shortcut_path_wide);
    var exe: [c.AS_PATH_CAP]u16 = undefined;
    const sys_len = c.GetSystemDirectoryW(&exe, exe.len);
    const exe_leaf = L("\\cmd.exe");
    try testing.expect(sys_len > 0 and sys_len + exe_leaf.len < exe.len);
    @memcpy(exe[sys_len..][0..exe_leaf.len], exe_leaf);
    exe[sys_len + exe_leaf.len] = 0;

    const arguments = L("/d /c echo shortcut>dock-launch.txt");
    {
        var link: [*c]c.IShellLinkW = null;
        try testing.expect(c.CoCreateInstance(&c.CLSID_ShellLink, null, c.CLSCTX_INPROC_SERVER, &c.IID_IShellLinkW, @ptrCast(&link)) >= 0);
        const vtable = link.*.lpVtbl.*;
        defer _ = vtable.Release.?(link);
        try testing.expect(vtable.SetPath.?(link, &exe) >= 0);
        try testing.expect(vtable.SetArguments.?(link, arguments) >= 0);
        try testing.expect(vtable.SetWorkingDirectory.?(link, root_w) >= 0);
        try testing.expect(vtable.SetShowCmd.?(link, c.SW_HIDE) >= 0);
        var file: [*c]c.IPersistFile = null;
        try testing.expect(vtable.QueryInterface.?(link, &c.IID_IPersistFile, @ptrCast(&file)) >= 0);
        defer _ = file.*.lpVtbl.*.Release.?(file);
        try testing.expect(file.*.lpVtbl.*.Save.?(file, shortcut_path_wide, c.TRUE) >= 0);
    }

    try testing.expect(c.as_pin_resolve_parsing_name(shortcut_path_wide, &candidate) != 0);
    try testing.expect(c.as_pins_insert(cfg, &candidate.pin, -1) != 0);
    try std.fs.cwd().deleteFile(shortcut_path);
    const app_pin = &cfg.dock.pinned[1];
    try testing.expect(c.as_apps_target_exists(app_pin) != 0);
    var link_info: c.AsShortcutInfo = undefined;
    try testing.expect(c.as_shortcut_read_lnk(&app_pin.target, &link_info) != 0);
    try testing.expectEqual(@as(c_int, 0), c.lstrcmpiW(&exe, &link_info.target));
    try testing.expectEqualSlices(u16, arguments, std.mem.sliceTo(&link_info.args, 0));
    try testing.expectEqual(@as(c_int, 0), c.lstrcmpiW(root_w, &link_info.working_dir));

    var launch = std.mem.zeroes(c.SHELLEXECUTEINFOW);
    launch.cbSize = @sizeOf(c.SHELLEXECUTEINFOW);
    launch.fMask = c.SEE_MASK_NOCLOSEPROCESS | c.SEE_MASK_NOASYNC | c.SEE_MASK_FLAG_NO_UI;
    launch.lpVerb = L("open");
    launch.lpFile = &app_pin.target;
    launch.nShow = c.SW_HIDE;
    try testing.expect(c.ShellExecuteExW(&launch) != 0 and launch.hProcess != null);
    defer _ = c.CloseHandle(launch.hProcess);
    try testing.expectEqual(@as(c.DWORD, c.WAIT_OBJECT_0), c.WaitForSingleObject(launch.hProcess, 5000));
    var test_dir = try std.fs.cwd().openDir(root, .{});
    defer test_dir.close();
    const launched = try test_dir.readFileAlloc(alloc, "dock-launch.txt", 64);
    defer alloc.free(launched);
    try testing.expectEqualStrings("shortcut\r\n", launched);
}

test "Dock groups Chrome's window under the plain executable pin and prefers the exact profile pin" {
    const chrome = L("C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe");
    const profile = L("Chrome.Profile.123");
    const fallback = c.as_apps_pin_window_match_rank(chrome, L("Chrome"), 0, chrome, profile);
    const exact = c.as_apps_pin_window_match_rank(chrome, profile, 1, chrome, profile);
    try testing.expect(fallback > 0 and exact > fallback);
    try testing.expectEqual(@as(c_int, 0), c.as_apps_pin_window_match_rank(chrome, L("Chrome.Profile.456"), 1, chrome, profile));
    try testing.expectEqual(@as(c_int, 0), c.as_apps_pin_window_match_rank(chrome, L("Chrome"), 0, L("C:\\Other\\chrome.exe"), profile));
    try testing.expectEqual(@as(c_int, 0), c.as_apps_pin_window_match_rank(chrome, L("Chrome"), 0, chrome, L("IndependentWebApp")));
    try testing.expectEqual(@as(c_int, 0), c.as_apps_pin_window_match_rank(chrome, L("Package!One"), 0, chrome, L("Package!Other")));
}

test "Dock pin identities match a legacy AUMID but keep separate profiles" {
    var cfg: c.AsConfig = undefined;
    c.as_config_init_defaults(&cfg);
    cfg.dock.pinned_count = 0;

    var app: c.AsAppEntry = std.mem.zeroes(c.AsAppEntry);
    @memcpy(app.id[0..L("af:Calc").len], L("af:Calc"));
    @memcpy(app.kind[0..L("uwp").len], L("uwp"));
    @memcpy(app.aumid[0..L("Example.Package!App").len], L("Example.Package!App"));
    @memcpy(app.launch_target[0..L("shell:AppsFolder\\Example.Package!App").len], L("shell:AppsFolder\\Example.Package!App"));
    var current: c.AsPinnedApp = undefined;
    c.as_catalog_pin_from_entry(&app, &current);
    try testing.expectEqualSlices(u16, L("aumid"), std.mem.sliceTo(&current.kind, 0));

    var legacy = current;
    @memset(&legacy.kind, 0);
    @memcpy(legacy.kind[0..L("uwp").len], L("uwp"));
    @memset(&legacy.id, 0);
    @memcpy(legacy.id[0..L("legacy").len], L("legacy"));
    try testing.expect(c.as_pins_insert(&cfg, &legacy, -1) != 0);
    try testing.expectEqual(@as(c_int, 0), c.as_apps_find_existing_pin(&cfg, &current));

    var url: c.AsPinnedApp = undefined;
    try testing.expect(c.as_apps_build_pin_from_file(L("C:\\Tools\\Site.URL"), &url) != 0);
    try testing.expectEqualSlices(u16, L("url"), std.mem.sliceTo(&url.kind, 0));
    try testing.expect(c.as_apps_build_pin_from_file(L("C:\\Tools\\Portal.appref-ms"), &url) != 0);
    try testing.expectEqualSlices(u16, L("appref-ms"), std.mem.sliceTo(&url.kind, 0));

    @memset(&current.app_user_model_id, 0);
    @memcpy(current.app_user_model_id[0..L("Example.Package!Other").len], L("Example.Package!Other"));
    try testing.expectEqual(@as(c_int, -1), c.as_apps_find_existing_pin(&cfg, &current));
}

test "pin mutations support file drop insert, drag reorder (A-AC6), and drag-out unpin" {
    var cfg: c.AsConfig = undefined;
    c.as_config_init_defaults(&cfg);
    const initial_count = cfg.dock.pinned_count;

    var pin_exe: c.AsPinnedApp = undefined;
    try testing.expect(c.as_apps_build_pin_from_file(L("C:\\Windows\\System32\\notepad.exe"), &pin_exe) != 0);
    try testing.expectEqualSlices(u16, L("exe"), std.mem.sliceTo(&pin_exe.kind, 0));

    // Insert at index 1; duplicate insert must be ignored
    try testing.expect(c.as_pins_insert(&cfg, &pin_exe, 1) != 0);
    try testing.expectEqual(initial_count + 1, cfg.dock.pinned_count);
    try testing.expect(c.as_pins_insert(&cfg, &pin_exe, 1) == 0);

    // Move 3rd item (index 2) to 1st position (index 0)
    var id0: [260:0]u16 = undefined;
    var id1: [260:0]u16 = undefined;
    var id2: [260:0]u16 = undefined;
    @memcpy(&id0, &cfg.dock.pinned[0].id);
    @memcpy(&id1, &cfg.dock.pinned[1].id);
    @memcpy(&id2, &cfg.dock.pinned[2].id);

    const new_order = [_][*:0]const u16{ &id2, &id0, &id1 };
    try testing.expect(c.as_pins_reorder(&cfg, @ptrCast(&new_order), 3) != 0);
    try testing.expectEqualSlices(u16, std.mem.sliceTo(&id2, 0), std.mem.sliceTo(&cfg.dock.pinned[0].id, 0));
    try testing.expectEqualSlices(u16, std.mem.sliceTo(&id0, 0), std.mem.sliceTo(&cfg.dock.pinned[1].id, 0));
    try testing.expectEqualSlices(u16, std.mem.sliceTo(&id1, 0), std.mem.sliceTo(&cfg.dock.pinned[2].id, 0));

    // Remove dropped pin
    try testing.expect(c.as_pins_remove_by_id(&cfg, &pin_exe.id) != 0);
    try testing.expectEqual(initial_count, cfg.dock.pinned_count);
}

test "milestone 5 status helpers: virtual adapter filter, audio & battery glyphs" {
    try testing.expect(c.as_status_is_virtual_adapter_name(L("Hyper-V Virtual Ethernet Adapter")) != 0);
    try testing.expect(c.as_status_is_virtual_adapter_name(L("Clash Meta Tunnel")) != 0);
    try testing.expect(c.as_status_is_virtual_adapter_name(L("Tailscale Tunnel")) != 0);
    try testing.expect(c.as_status_is_virtual_adapter_name(L("Realtek Gaming 2.5GbE Family Controller")) == 0);
    try testing.expect(c.as_status_is_virtual_adapter_name(L("Intel(R) Wi-Fi 6E AX211 160MHz")) == 0);

    try testing.expectEqual(@as(u16, 0xE74F), c.as_status_volume_glyph_for(0.5, 1));
    try testing.expectEqual(@as(u16, 0xE992), c.as_status_volume_glyph_for(0.0, 0));
    try testing.expectEqual(@as(u16, 0xE993), c.as_status_volume_glyph_for(0.2, 0));
    try testing.expectEqual(@as(u16, 0xE994), c.as_status_volume_glyph_for(0.5, 0));
    try testing.expectEqual(@as(u16, 0xE995), c.as_status_volume_glyph_for(0.9, 0));

    // Charging uses bolt glyph range (0xEBAB..), non-charging uses 0xEBA0..
    try testing.expect(c.as_status_battery_glyph(80, 1) != c.as_status_battery_glyph(80, 0));
    try testing.expectEqual(@as(u16, 0xEBA8), c.as_status_battery_glyph(80, 0));
    try testing.expectEqual(@as(u16, 0xEBB3), c.as_status_battery_glyph(80, 1));
}

test "milestone 5 calendar math: leap years and Monday-first 42-day grid" {
    try testing.expectEqual(@as(c_int, 29), c.as_calendar_days_in_month(2024, 2));
    try testing.expectEqual(@as(c_int, 28), c.as_calendar_days_in_month(2026, 2));
    try testing.expectEqual(@as(c_int, 28), c.as_calendar_days_in_month(1900, 2));
    try testing.expectEqual(@as(c_int, 29), c.as_calendar_days_in_month(2000, 2));

    // 2026-11-30 is Monday (0)
    try testing.expectEqual(@as(c_int, 0), c.as_calendar_weekday_monday0(2026, 11, 30));
    // 2026-11-01 is Sunday (6 in Monday-first indexing)
    try testing.expectEqual(@as(c_int, 6), c.as_calendar_weekday_monday0(2026, 11, 1));

    var days: [42]c_int = undefined;
    var in_month: [42]c.BOOL = undefined;
    var is_today: [42]c.BOOL = undefined;
    c.as_calendar_build_month_grid(2026, 11, 2026, 11, 30, &days, &in_month, &is_today);
    // Index 6 should be Nov 1 (in_month=1), index 0..5 are Oct 26..31 (in_month=0)
    try testing.expectEqual(@as(c_int, 26), days[0]);
    try testing.expectEqual(@as(c.BOOL, 0), in_month[0]);
    try testing.expectEqual(@as(c_int, 1), days[6]);
    try testing.expectEqual(@as(c.BOOL, 1), in_month[6]);
    // Nov 30 is at index 6 + 29 = 35 and marked today
    try testing.expectEqual(@as(c_int, 30), days[35]);
    try testing.expectEqual(@as(c.BOOL, 1), is_today[35]);
}

test "milestone 5 CLI parses on-demand native panel flags with anchor coordinates" {
    const argv_cc = [_][*:0]const u16{ L("AquaShell.exe"), L("--panel-control-center"), L("1420"), L("28") };
    const cc = c.as_cli_parse(@intCast(argv_cc.len), @ptrCast(&argv_cc));
    try testing.expect(cc.panel_control_center != 0);
    try testing.expectEqual(@as(c_long, 1420), cc.panel_anchor.x);
    try testing.expectEqual(@as(c_long, 28), cc.panel_anchor.y);
    try testing.expect(cc.unknown_arg == 0);

    const argv_cal = [_][*:0]const u16{ L("AquaShell.exe"), L("--panel-calendar"), L("1850"), L("28") };
    const cal = c.as_cli_parse(@intCast(argv_cal.len), @ptrCast(&argv_cal));
    try testing.expect(cal.panel_calendar != 0);
    try testing.expectEqual(@as(c_long, 1850), cal.panel_anchor.x);
    try testing.expectEqual(@as(c_long, 28), cal.panel_anchor.y);
    try testing.expect(cal.unknown_arg == 0);
}

test "milestone 6 CLI parses --panel-launchpad with cursor coords and previous foreground hwnd" {
    const argv_lp = [_][*:0]const u16{ L("AquaShell.exe"), L("--panel-launchpad"), L("960"), L("540"), L("1A2B3C") };
    const lp = c.as_cli_parse(@intCast(argv_lp.len), @ptrCast(&argv_lp));
    try testing.expect(lp.panel_launchpad != 0);
    try testing.expectEqual(@as(c_long, 960), lp.panel_anchor.x);
    try testing.expectEqual(@as(c_long, 540), lp.panel_anchor.y);
    try testing.expectEqual(@as(usize, 0x1A2B3C), @intFromPtr(lp.panel_prev_hwnd));
    try testing.expect(lp.unknown_arg == 0);
}

test "milestone 6 pinyin table & matcher score CJK initials, full pinyin, highlights, and recent boost" {
    const pinyin_bin = @embedFile("pinyin_bin");
    try testing.expect(c.as_pinyin_init_from_memory(pinyin_bin.ptr, pinyin_bin.len) != 0);
    defer c.as_pinyin_shutdown();

    try testing.expect(c.as_pinyin_is_loaded() != 0);

    var key_notepad: c.AsPinyinKey = undefined;
    c.as_pinyin_build_key(L("记事本"), &key_notepad);

    const m_initials = c.as_pinyin_match(L("记事本"), &key_notepad, L("jsb"));
    try testing.expectEqual(@as(c_int, 700), m_initials.score);
    try testing.expectEqual(@as(c_int, 0), m_initials.highlight_start);
    try testing.expectEqual(@as(c_int, 3), m_initials.highlight_length);

    const m_full = c.as_pinyin_match(L("记事本"), &key_notepad, L("jishiben"));
    try testing.expectEqual(@as(c_int, 650), m_full.score);

    const m_prefix = c.as_pinyin_match(L("记事本"), &key_notepad, L("记事"));
    try testing.expectEqual(@as(c_int, 900), m_prefix.score);
    try testing.expectEqual(@as(c_int, 0), m_prefix.highlight_start);
    try testing.expectEqual(@as(c_int, 2), m_prefix.highlight_length);

    var key_vsc: c.AsPinyinKey = undefined;
    c.as_pinyin_build_key(L("Visual Studio Code"), &key_vsc);
    const m_vsc = c.as_pinyin_match(L("Visual Studio Code"), &key_vsc, L("vsc"));
    try testing.expectEqual(@as(c_int, 700), m_vsc.score);
    const m_word = c.as_pinyin_match(L("Visual Studio Code"), &key_vsc, L("code"));
    try testing.expectEqual(@as(c_int, 800), m_word.score);

    // Recent-20 boost promotes recently launched matching app above older sibling
    var apps: [2]c.AsAppEntry = std.mem.zeroes([2]c.AsAppEntry);
    var keys: [2]c.AsPinyinKey = undefined;
    @memcpy(apps[0].id[0..8], L("af:app.1"));
    @memcpy(apps[0].name[0..14], L("Microsoft Edge"));
    @memcpy(apps[1].id[0..8], L("af:app.2"));
    @memcpy(apps[1].name[0..19], L("Microsoft Edge Beta"));
    c.as_pinyin_build_key(&apps[0].name, &keys[0]);
    c.as_pinyin_build_key(&apps[1].name, &keys[1]);

    var recent: c.AsRecentConfig = std.mem.zeroes(c.AsRecentConfig);
    @memcpy(recent.app_ids[0][0..8], L("af:app.2"));
    recent.count = 1;

    var matches: [4]c.AsAppMatch = undefined;
    const found = c.as_search_match_apps(&apps, &keys, 2, L("edge"), &recent, &matches, 4);
    try testing.expectEqual(@as(c_int, 2), found);
    try testing.expectEqual(@as(c_int, 1), matches[0].app_index);
    try testing.expect(matches[0].match.score > matches[1].match.score);
}

test "milestone 6 launchpad adaptive grid sizing and pagination across 100% and 150% DPI" {
    var cols: c_int = 0;
    var rows: c_int = 0;

    // 2560x1600 @ 150% DPI -> viewport ~2560x1243 px -> 7x5 full grid
    c.as_launchpad_compute_grid(2560, 1243, 144, 7, 5, &cols, &rows);
    try testing.expectEqual(@as(c_int, 7), cols);
    try testing.expectEqual(@as(c_int, 5), rows);

    // Compact 1366x768 @ 100% DPI -> viewport 530 px -> adaptive row reduction to 4 rows
    c.as_launchpad_compute_grid(1366, 530, 96, 7, 5, &cols, &rows);
    try testing.expectEqual(@as(c_int, 7), cols);
    try testing.expectEqual(@as(c_int, 4), rows);

    try testing.expectEqual(@as(c_int, 1), c.as_launchpad_page_count(0, 7, 5));
    try testing.expectEqual(@as(c_int, 1), c.as_launchpad_page_count(35, 7, 5));
    try testing.expectEqual(@as(c_int, 2), c.as_launchpad_page_count(36, 7, 5));
    try testing.expectEqual(@as(c_int, 3), c.as_launchpad_page_count(71, 7, 5));
}

test "launchpad user store add deduplicate reorder remove and JSON roundtrip" {
    var items: ?[*]c.AsLaunchpadItem = null;
    var count: c_int = 0;
    defer if (items) |p| std.c.free(p);

    var a = std.mem.zeroes(c.AsLaunchpadItem);
    @memcpy(a.name[0..3], L("记事本"));
    @memcpy(a.target[0..28], L("C:\\Windows\\System32\\note.exe"));
    @memcpy(a.icon_source[0..28], L("C:\\Windows\\System32\\note.exe"));

    var b = std.mem.zeroes(c.AsLaunchpadItem);
    @memcpy(b.name[0..4], L("Code"));
    @memcpy(b.target[0..16], L("C:\\Apps\\Code.exe"));
    @memcpy(b.args[0..6], L("--fast"));
    @memcpy(b.icon_source[0..16], L("C:\\Apps\\Code.exe"));

    try testing.expect(c.as_launchpad_store_add_unique(@ptrCast(&items), &count, &a) != 0);
    // Duplicate target+args is rejected case-insensitively
    try testing.expect(c.as_launchpad_store_add_unique(@ptrCast(&items), &count, &a) == 0);
    try testing.expect(c.as_launchpad_store_add_unique(@ptrCast(&items), &count, &b) != 0);
    try testing.expectEqual(@as(c_int, 2), count);

    // Move item 1 -> 0
    try testing.expect(c.as_launchpad_store_move(items, count, 1, 0) != 0);
    try testing.expect(std.mem.eql(u16, items.?[0].name[0..4], L("Code")));

    // Save & reload roundtrip to temp file
    var tmp_dir: [512]u16 = std.mem.zeroes([512]u16);
    const n = c.GetTempPathW(512, &tmp_dir);
    try testing.expect(n > 0);
    var path_buf: [600]u16 = std.mem.zeroes([600]u16);
    @memcpy(path_buf[0..n], tmp_dir[0..n]);
    const suffix = L("aquashell_lp_store_test.json");
    @memcpy(path_buf[n .. n + suffix.len], suffix);

    try testing.expect(c.as_launchpad_store_save(&path_buf, items, count) != 0);
    defer _ = c.DeleteFileW(&path_buf);

    var reloaded: ?[*]c.AsLaunchpadItem = null;
    var reloaded_count: c_int = 0;
    defer if (reloaded) |p| std.c.free(p);
    try testing.expect(c.as_launchpad_store_load(&path_buf, @ptrCast(&reloaded), &reloaded_count) != 0);
    try testing.expectEqual(@as(c_int, 2), reloaded_count);
    try testing.expect(std.mem.eql(u16, reloaded.?[0].name[0..4], L("Code")));
    try testing.expect(std.mem.eql(u16, reloaded.?[1].name[0..3], L("记事本")));

    // Remove item 0
    try testing.expect(c.as_launchpad_store_remove_at(reloaded, &reloaded_count, 0) != 0);
    try testing.expectEqual(@as(c_int, 1), reloaded_count);
    try testing.expect(std.mem.eql(u16, reloaded.?[0].name[0..3], L("记事本")));
}

test "milestone 7 CLI parses --panel-spotlight with cursor coords and previous hwnd" {
    const argv_sp = [_][*:0]const u16{ L("AquaShell.exe"), L("--panel-spotlight"), L("1280"), L("720"), L("2B3C4D") };
    const sp = c.as_cli_parse(@intCast(argv_sp.len), @ptrCast(&argv_sp));
    try testing.expect(sp.panel_spotlight != 0);
    try testing.expectEqual(@as(c_long, 1280), sp.panel_anchor.x);
    try testing.expectEqual(@as(c_long, 720), sp.panel_anchor.y);
    try testing.expectEqual(@as(usize, 0x2B3C4D), @intFromPtr(sp.panel_prev_hwnd));
    try testing.expect(sp.unknown_arg == 0);
}

test "milestone 7 hotkey parser handles modifiers, keys, and rejects invalid combos" {
    var mods: c.UINT = 0;
    var vk: c.UINT = 0;

    try testing.expect(c.as_hotkey_parse("Alt+Space", &mods, &vk) != 0);
    try testing.expectEqual(@as(c.UINT, c.MOD_ALT), mods);
    try testing.expectEqual(@as(c.UINT, c.VK_SPACE), vk);

    try testing.expect(c.as_hotkey_parse("Ctrl+Alt+L", &mods, &vk) != 0);
    try testing.expectEqual(@as(c.UINT, c.MOD_CONTROL | c.MOD_ALT), mods);
    try testing.expectEqual(@as(c.UINT, 'L'), vk);

    try testing.expect(c.as_hotkey_parse("Win+Shift+F5", &mods, &vk) != 0);
    try testing.expectEqual(@as(c.UINT, c.MOD_WIN | c.MOD_SHIFT), mods);
    try testing.expectEqual(@as(c.UINT, c.VK_F5), vk);

    try testing.expect(c.as_hotkey_parse("Alt+Q", &mods, &vk) != 0);
    try testing.expectEqual(@as(c.UINT, c.MOD_ALT), mods);
    try testing.expectEqual(@as(c.UINT, 'Q'), vk);

    // Must require at least one modifier and valid key
    try testing.expect(c.as_hotkey_parse("Space", &mods, &vk) == 0);
    try testing.expect(c.as_hotkey_parse("Alt+", &mods, &vk) == 0);
    try testing.expect(c.as_hotkey_parse("Alt+BogusKey", &mods, &vk) == 0);
    try testing.expect(c.as_hotkey_parse("", &mods, &vk) == 0);
}

test "milestone 7 calculator evaluates arithmetic, powers, postfix, functions, full-width, and rejects plain numbers" {
    var v: f64 = 0;
    var fmt: [64]u16 = undefined;

    try testing.expect(c.as_calc_try_evaluate(L("12*8+3"), &v) != 0);
    try testing.expectEqual(@as(f64, 99.0), v);
    c.as_calc_format(v, &fmt, fmt.len);
    try testing.expectEqualSlices(u16, L("99"), std.mem.sliceTo(&fmt, 0));

    // Right-associative power: 2^3^2 = 2^9 = 512
    try testing.expect(c.as_calc_try_evaluate(L("2^3^2"), &v) != 0);
    try testing.expectEqual(@as(f64, 512.0), v);

    // Full-width Chinese operators & trailing '='
    try testing.expect(c.as_calc_try_evaluate(L("（10＋5）×2＝"), &v) != 0);
    try testing.expectEqual(@as(f64, 30.0), v);

    // Postfix % and factorial !
    try testing.expect(c.as_calc_try_evaluate(L("200 * 50%"), &v) != 0);
    try testing.expectEqual(@as(f64, 100.0), v);
    try testing.expect(c.as_calc_try_evaluate(L("5!"), &v) != 0);
    try testing.expectEqual(@as(f64, 120.0), v);

    // Functions & constants
    try testing.expect(c.as_calc_try_evaluate(L("sqrt(16) + round(2.6)"), &v) != 0);
    try testing.expectEqual(@as(f64, 7.0), v);
    try testing.expect(c.as_calc_try_evaluate(L("17 mod 5"), &v) != 0);
    try testing.expectEqual(@as(f64, 2.0), v);

    // Plain numbers and invalid expressions must NOT evaluate as calculations
    try testing.expect(c.as_calc_try_evaluate(L("2026"), &v) == 0);
    try testing.expect(c.as_calc_try_evaluate(L("1 / 0"), &v) == 0);
    try testing.expect(c.as_calc_try_evaluate(L("sqrt(-4)"), &v) == 0);
    try testing.expect(c.as_calc_try_evaluate(L("notepad"), &v) == 0);
}

test "Launchpad moves desktop shortcuts both ways, persists the move and preserves name conflicts" {
    const alloc = testing.allocator;
    const hr = c.CoInitializeEx(null, c.COINIT_APARTMENTTHREADED);
    defer if (hr >= 0) c.CoUninitialize();

    const temp = try std.process.getEnvVarOwned(alloc, "TEMP");
    defer alloc.free(temp);
    const root = try std.fmt.allocPrint(alloc, "{s}\\aquashell-lp-transfer-{d}", .{ temp, std.time.milliTimestamp() });
    defer alloc.free(root);
    try std.fs.cwd().makePath(root);
    defer std.fs.cwd().deleteTree(root) catch {};
    var sandbox = try std.fs.cwd().openDir(root, .{});
    defer sandbox.close();
    try sandbox.makeDir("Desktop");
    try sandbox.makeDir("Desktop\\Folder");
    try sandbox.makeDir("blocked.json");

    const locations = [_][]const u8{ "Desktop", "Desktop\\Website.url", "launchpad.json", "Desktop\\Folder\\Website.url", "blocked.json" };
    var wide: [locations.len][:0]u16 = undefined;
    var wide_count: usize = 0;
    defer for (wide[0..wide_count]) |w| alloc.free(w);
    for (locations, 0..) |sub, i| {
        const path = try std.fmt.allocPrint(alloc, "{s}\\{s}", .{ root, sub });
        defer alloc.free(path);
        wide[i] = try std.unicode.utf8ToUtf16LeAllocZ(alloc, path);
        wide_count += 1;
    }
    const desktop, const source, const store, const nested, const bad_store = wide;
    const original = "[InternetShortcut]\r\nURL=https://example.com/original\r\n";
    const other = "[InternetShortcut]\r\nURL=https://example.com/other\r\n";
    try sandbox.writeFile(.{ .sub_path = locations[1], .data = original });
    try sandbox.writeFile(.{ .sub_path = locations[3], .data = other });

    var items: ?[*]c.AsLaunchpadItem = null;
    defer if (items) |list| std.c.free(list);
    var count: c_int = 0;
    try testing.expect(c.as_launchpad_store_import_desktop_shortcut(bad_store, null, desktop, source, @ptrCast(&items), &count) == 0);
    try sandbox.access(locations[1], .{});
    try testing.expect(c.as_launchpad_store_import_desktop_shortcut(store, null, desktop, nested, @ptrCast(&items), &count) == 0);
    try sandbox.access(locations[3], .{});
    try testing.expect(c.as_launchpad_store_import_desktop_shortcut(store, null, desktop, source, @ptrCast(&items), &count) != 0);
    try testing.expectError(error.FileNotFound, sandbox.access(locations[1], .{}));
    try testing.expectEqual(@as(c_int, 1), count);
    const private = try std.unicode.utf16LeToUtf8Alloc(alloc, std.mem.sliceTo(&items.?[0].desktop_shortcut, 0));
    defer alloc.free(private);
    const saved = try std.fs.cwd().readFileAlloc(alloc, private, 1024);
    defer alloc.free(saved);
    try testing.expectEqualStrings(original, saved);

    std.c.free(items.?);
    items = null;
    try testing.expect(c.as_launchpad_store_load(store, @ptrCast(&items), &count) != 0);
    try testing.expectEqual(@as(c_int, 1), count);
    try testing.expectEqualSlices(u16, std.mem.sliceTo(&items.?[0].target, 0), std.mem.sliceTo(&items.?[0].desktop_shortcut, 0));
    try sandbox.writeFile(.{ .sub_path = locations[1], .data = other });
    try testing.expect(c.as_launchpad_store_export_to_desktop(store, desktop, items, &count, 0) != 0);
    try testing.expectEqual(@as(c_int, 0), count);
    try testing.expectError(error.FileNotFound, std.fs.cwd().access(private, .{}));
    const existing = try sandbox.readFileAlloc(alloc, locations[1], 1024);
    defer alloc.free(existing);
    try testing.expectEqualStrings(other, existing);
    const returned = try sandbox.readFileAlloc(alloc, "Desktop\\Website (2).url", 1024);
    defer alloc.free(returned);
    try testing.expectEqualStrings(original, returned);

    var legacy = std.mem.zeroes(c.AsLaunchpadItem);
    setWide(&legacy.name, "Legacy cmd");
    setWide(&legacy.args, "/d /c echo hello");
    const sys_len = c.GetSystemDirectoryW(&legacy.target, legacy.target.len);
    const cmd = L("\\cmd.exe");
    try testing.expect(sys_len > 0 and sys_len + cmd.len < legacy.target.len);
    @memcpy(legacy.target[sys_len..][0..cmd.len], cmd);
    try testing.expect(c.as_launchpad_store_add_unique(@ptrCast(&items), &count, &legacy) != 0);
    try testing.expect(c.as_launchpad_store_export_to_desktop(store, desktop, items, &count, 0) != 0);
    const exported = try std.fmt.allocPrint(alloc, "{s}\\Desktop\\Legacy cmd.lnk", .{root});
    defer alloc.free(exported);
    const exported_w = try std.unicode.utf8ToUtf16LeAllocZ(alloc, exported);
    defer alloc.free(exported_w);
    var info: c.AsShortcutInfo = undefined;
    try testing.expect(c.as_shortcut_read_lnk(exported_w, &info) != 0);
    try testing.expectEqual(@as(c_int, 0), c.lstrcmpiW(&legacy.target, &info.target));
    try testing.expectEqualSlices(u16, L("/d /c echo hello"), std.mem.sliceTo(&info.args, 0));

    try testing.expect(c.as_launchpad_store_import_desktop_shortcut(store, null, desktop, exported_w, @ptrCast(&items), &count) != 0);
    try testing.expectError(error.FileNotFound, sandbox.access("Desktop\\Legacy cmd.lnk", .{}));
    try testing.expect(c.as_shortcut_read_lnk(&items.?[0].desktop_shortcut, &info) != 0);
    try testing.expectEqualSlices(u16, L("/d /c echo hello"), std.mem.sliceTo(&info.args, 0));
    try testing.expect(c.as_launchpad_store_export_to_desktop(store, desktop, items, &count, 0) != 0);
    try sandbox.access("Desktop\\Legacy cmd.lnk", .{});
    var reopened: ?[*]c.AsLaunchpadItem = null;
    defer if (reopened) |list| std.c.free(list);
    try testing.expect(c.as_launchpad_store_load(store, @ptrCast(&reopened), &count) != 0);
    try testing.expectEqual(@as(c_int, 0), count);

    const folder = try std.fmt.allocPrint(alloc, "{s}\\Desktop\\Folder", .{root});
    defer alloc.free(folder);
    const folder_w = try std.unicode.utf8ToUtf16LeAllocZ(alloc, folder);
    defer alloc.free(folder_w);
    try testing.expect(c.as_launchpad_is_desktop_shortcut(desktop, folder_w) != 0);
    try testing.expect(c.as_launchpad_store_import_desktop_shortcut(store, null, desktop, folder_w, @ptrCast(&reopened), &count) != 0);
    try testing.expectEqual(@as(c_int, 1), count);
    try testing.expectError(error.FileNotFound, sandbox.access("Desktop\\Folder", .{}));
    try testing.expectEqualSlices(u16, L("Folder"), std.mem.sliceTo(&reopened.?[0].name, 0));
    const held = try std.unicode.utf16LeToUtf8Alloc(alloc, std.mem.sliceTo(&reopened.?[0].desktop_shortcut, 0));
    defer alloc.free(held);
    const held_file = try std.fmt.allocPrint(alloc, "{s}\\Website.url", .{held});
    defer alloc.free(held_file);
    const held_data = try std.fs.cwd().readFileAlloc(alloc, held_file, 1024);
    defer alloc.free(held_data);
    try testing.expectEqualStrings(other, held_data);

    try sandbox.makeDir("Desktop\\Folder");
    try testing.expect(c.as_launchpad_store_export_to_desktop(store, desktop, reopened, &count, 0) != 0);
    try testing.expectEqual(@as(c_int, 0), count);
    try testing.expectError(error.FileNotFound, std.fs.cwd().access(held, .{}));
    const back = try sandbox.readFileAlloc(alloc, "Desktop\\Folder (2)\\Website.url", 1024);
    defer alloc.free(back);
    try testing.expectEqualStrings(other, back);

    const custom = try std.fmt.allocPrint(alloc, "{s}\\Custom\\Nested", .{root});
    defer alloc.free(custom);
    const custom_w = try std.unicode.utf8ToUtf16LeAllocZ(alloc, custom);
    defer alloc.free(custom_w);
    const inside = try std.fmt.allocPrint(alloc, "{s}\\Desktop\\Inside", .{root});
    defer alloc.free(inside);
    const inside_w = try std.unicode.utf8ToUtf16LeAllocZ(alloc, inside);
    defer alloc.free(inside_w);
    try testing.expect(c.as_launchpad_storage_root_allowed(desktop, custom_w) != 0);
    try testing.expect(c.as_launchpad_storage_root_allowed(desktop, desktop) == 0);
    try testing.expect(c.as_launchpad_storage_root_allowed(desktop, inside_w) == 0);

    try sandbox.makeDir("Desktop\\Second");
    try sandbox.writeFile(.{ .sub_path = "Desktop\\Second\\a.txt", .data = "payload" });
    const second = try std.fmt.allocPrint(alloc, "{s}\\Desktop\\Second", .{root});
    defer alloc.free(second);
    const second_w = try std.unicode.utf8ToUtf16LeAllocZ(alloc, second);
    defer alloc.free(second_w);
    try testing.expect(c.as_launchpad_store_import_desktop_shortcut(store, inside_w, desktop, second_w, @ptrCast(&reopened), &count) == 0);
    try sandbox.access("Desktop\\Second\\a.txt", .{});
    try testing.expect(c.as_launchpad_store_import_desktop_shortcut(store, custom_w, desktop, second_w, @ptrCast(&reopened), &count) != 0);
    try testing.expectError(error.FileNotFound, sandbox.access("Desktop\\Second", .{}));
    const in_custom = try std.unicode.utf16LeToUtf8Alloc(alloc, std.mem.sliceTo(&reopened.?[0].desktop_shortcut, 0));
    defer alloc.free(in_custom);
    try testing.expect(std.mem.startsWith(u8, in_custom, custom));

    const moved_root = try std.fmt.allocPrint(alloc, "{s}\\Moved", .{root});
    defer alloc.free(moved_root);
    const moved_root_w = try std.unicode.utf8ToUtf16LeAllocZ(alloc, moved_root);
    defer alloc.free(moved_root_w);
    var moved: c_int = -1;
    var failed: c_int = -1;
    try testing.expect(c.as_launchpad_store_relocate(store, moved_root_w, 0, &moved, &failed) != 0);
    try testing.expectEqual(@as(c_int, 1), moved);
    try testing.expectEqual(@as(c_int, 0), failed);
    try testing.expectError(error.FileNotFound, std.fs.cwd().access(in_custom, .{}));
    try testing.expect(c.as_launchpad_store_relocate(store, moved_root_w, 0, &moved, &failed) != 0);
    try testing.expectEqual(@as(c_int, 0), moved);

    std.c.free(reopened.?);
    reopened = null;
    try testing.expect(c.as_launchpad_store_load(store, @ptrCast(&reopened), &count) != 0);
    try testing.expectEqual(@as(c_int, 1), count);
    const relocated = try std.unicode.utf16LeToUtf8Alloc(alloc, std.mem.sliceTo(&reopened.?[0].desktop_shortcut, 0));
    defer alloc.free(relocated);
    try testing.expect(std.mem.startsWith(u8, relocated, moved_root));
    try testing.expectEqualSlices(u16, std.mem.sliceTo(&reopened.?[0].desktop_shortcut, 0), std.mem.sliceTo(&reopened.?[0].target, 0));
    const relocated_file = try std.fmt.allocPrint(alloc, "{s}\\a.txt", .{relocated});
    defer alloc.free(relocated_file);
    const relocated_data = try std.fs.cwd().readFileAlloc(alloc, relocated_file, 64);
    defer alloc.free(relocated_data);
    try testing.expectEqualStrings("payload", relocated_data);

    try testing.expect(c.as_launchpad_store_export_to_desktop(store, desktop, reopened, &count, 0) != 0);
    const home = try sandbox.readFileAlloc(alloc, "Desktop\\Second\\a.txt", 64);
    defer alloc.free(home);
    try testing.expectEqualStrings("payload", home);
}

test "Launchpad keeps moved items under their own names and flattens old holder folders" {
    const alloc = testing.allocator;
    const hr = c.CoInitializeEx(null, c.COINIT_APARTMENTTHREADED);
    defer if (hr >= 0) c.CoUninitialize();
    const temp = try std.process.getEnvVarOwned(alloc, "TEMP");
    defer alloc.free(temp);
    const root = try std.fmt.allocPrint(alloc, "{s}\\aquashell-lp-names-{d}", .{ temp, std.time.milliTimestamp() });
    defer alloc.free(root);
    try std.fs.cwd().makePath(root);
    defer std.fs.cwd().deleteTree(root) catch {};
    var sandbox = try std.fs.cwd().openDir(root, .{});
    defer sandbox.close();
    const url = "[InternetShortcut]\r\nURL=https://example.com/\r\n";
    try sandbox.makePath("Desktop\\Docs");
    try sandbox.makePath("Store\\{0E4436A1-2DCE-4032-8ACB-6637D581E6DB}");
    try sandbox.writeFile(.{ .sub_path = "Desktop\\Site.url", .data = url });
    try sandbox.writeFile(.{ .sub_path = "Store\\Site.url", .data = url });
    try sandbox.writeFile(.{ .sub_path = "Store\\{0E4436A1-2DCE-4032-8ACB-6637D581E6DB}\\Old.url", .data = url });

    const p = struct {
        fn w(a: std.mem.Allocator, comptime fmt: []const u8, args: anytype) ![:0]u16 {
            const s = try std.fmt.allocPrint(a, fmt, args);
            defer a.free(s);
            return std.unicode.utf8ToUtf16LeAllocZ(a, s);
        }
        fn path(a: std.mem.Allocator, field: []const u16) ![]u8 {
            return std.unicode.utf16LeToUtf8Alloc(a, std.mem.sliceTo(field, 0));
        }
    };
    const desktop = try p.w(alloc, "{s}\\Desktop", .{root});
    defer alloc.free(desktop);
    const store = try p.w(alloc, "{s}\\launchpad.json", .{root});
    defer alloc.free(store);
    const storage = try p.w(alloc, "{s}\\Store", .{root});
    defer alloc.free(storage);
    const site = try p.w(alloc, "{s}\\Desktop\\Site.url", .{root});
    defer alloc.free(site);
    const docs = try p.w(alloc, "{s}\\Desktop\\Docs", .{root});
    defer alloc.free(docs);

    var legacy = std.mem.zeroes(c.AsLaunchpadItem);
    setWide(&legacy.name, "Old");
    const old_file = try p.w(alloc, "{s}\\Store\\{{0E4436A1-2DCE-4032-8ACB-6637D581E6DB}}\\Old.url", .{root});
    defer alloc.free(old_file);
    @memcpy(legacy.target[0..old_file.len], old_file);
    @memcpy(legacy.icon_source[0..old_file.len], old_file);
    @memcpy(legacy.desktop_shortcut[0..old_file.len], old_file);
    try testing.expect(c.as_launchpad_store_save(store, &legacy, 1) != 0);

    var moved: c_int = -1;
    var failed: c_int = -1;
    try testing.expect(c.as_launchpad_store_relocate(store, storage, 1, &moved, &failed) != 0);
    try testing.expectEqual(@as(c_int, 1), moved);
    try sandbox.access("Store\\Old.url", .{});
    try testing.expectError(error.FileNotFound, sandbox.access("Store\\{0E4436A1-2DCE-4032-8ACB-6637D581E6DB}", .{}));
    try testing.expect(c.as_launchpad_store_relocate(store, storage, 1, &moved, &failed) != 0);
    try testing.expectEqual(@as(c_int, 0), moved);

    var items: ?[*]c.AsLaunchpadItem = null;
    defer if (items) |list| std.c.free(list);
    var count: c_int = 0;
    try testing.expect(c.as_launchpad_store_load(store, @ptrCast(&items), &count) != 0);
    try testing.expect(c.as_launchpad_store_import_desktop_shortcut(store, storage, desktop, site, @ptrCast(&items), &count) != 0);
    try testing.expect(c.as_launchpad_store_import_desktop_shortcut(store, storage, desktop, docs, @ptrCast(&items), &count) != 0);
    try testing.expectEqual(@as(c_int, 3), count);
    const old_now = try p.path(alloc, &items.?[0].desktop_shortcut);
    defer alloc.free(old_now);
    const site_now = try p.path(alloc, &items.?[1].desktop_shortcut);
    defer alloc.free(site_now);
    const docs_now = try p.path(alloc, &items.?[2].desktop_shortcut);
    defer alloc.free(docs_now);
    try testing.expect(std.mem.endsWith(u8, old_now, "\\Store\\Old.url"));
    try testing.expect(std.mem.endsWith(u8, site_now, "\\Store\\Site (2).url"));
    try testing.expect(std.mem.endsWith(u8, docs_now, "\\Store\\Docs"));

    try testing.expect(c.as_launchpad_store_discard_owned(&items.?[2]) == 0);
    try sandbox.access("Store\\Docs", .{});
}

test "milestone 7 file index excludes build dirs, walks temp tree, roundtrips binary cache, and queries by name + pinyin" {
    const pinyin_bin = @embedFile("pinyin_bin");
    try testing.expect(c.as_pinyin_init_from_memory(pinyin_bin.ptr, pinyin_bin.len) != 0);
    defer c.as_pinyin_shutdown();

    try testing.expect(c.as_file_index_is_excluded_dir(L("node_modules")) != 0);
    try testing.expect(c.as_file_index_is_excluded_dir(L(".git")) != 0);
    try testing.expect(c.as_file_index_is_excluded_dir(L(".hidden")) != 0);
    try testing.expect(c.as_file_index_is_excluded_dir(L("Documents")) == 0);

    var tmp_root: [512]u16 = std.mem.zeroes([512]u16);
    const n = c.GetTempPathW(512, &tmp_root);
    try testing.expect(n > 0);

    var box: [512]u16 = std.mem.zeroes([512]u16);
    @memcpy(box[0..n], tmp_root[0..n]);
    const box_name = L("AquaShellM7FileTest");
    @memcpy(box[n .. n + box_name.len], box_name);
    _ = c.CreateDirectoryW(&box, null);

    var nm_dir: [512]u16 = std.mem.zeroes([512]u16);
    @memcpy(nm_dir[0 .. n + box_name.len], box[0 .. n + box_name.len]);
    const nm_suf = L("\\node_modules");
    @memcpy(nm_dir[n + box_name.len .. n + box_name.len + nm_suf.len], nm_suf);
    _ = c.CreateDirectoryW(&nm_dir, null);

    var f1: [512]u16 = std.mem.zeroes([512]u16);
    @memcpy(f1[0 .. n + box_name.len], box[0 .. n + box_name.len]);
    const f1_suf = L("\\report.docx");
    @memcpy(f1[n + box_name.len .. n + box_name.len + f1_suf.len], f1_suf);
    const h1 = c.CreateFileW(&f1, c.GENERIC_WRITE, 0, null, c.CREATE_ALWAYS, c.FILE_ATTRIBUTE_NORMAL, null);
    try testing.expect(h1 != c.INVALID_HANDLE_VALUE);
    _ = c.CloseHandle(h1);
    defer _ = c.DeleteFileW(&f1);

    var f2: [512]u16 = std.mem.zeroes([512]u16);
    @memcpy(f2[0 .. n + box_name.len], box[0 .. n + box_name.len]);
    const f2_suf = L("\\实验报告.pdf");
    @memcpy(f2[n + box_name.len .. n + box_name.len + f2_suf.len], f2_suf);
    const h2 = c.CreateFileW(&f2, c.GENERIC_WRITE, 0, null, c.CREATE_ALWAYS, c.FILE_ATTRIBUTE_NORMAL, null);
    try testing.expect(h2 != c.INVALID_HANDLE_VALUE);
    _ = c.CloseHandle(h2);
    defer _ = c.DeleteFileW(&f2);

    var f_ignored: [512]u16 = std.mem.zeroes([512]u16);
    @memcpy(f_ignored[0 .. n + box_name.len + nm_suf.len], nm_dir[0 .. n + box_name.len + nm_suf.len]);
    const fi_suf = L("\\report_hidden.js");
    @memcpy(f_ignored[n + box_name.len + nm_suf.len .. n + box_name.len + nm_suf.len + fi_suf.len], fi_suf);
    const h3 = c.CreateFileW(&f_ignored, c.GENERIC_WRITE, 0, null, c.CREATE_ALWAYS, c.FILE_ATTRIBUTE_NORMAL, null);
    try testing.expect(h3 != c.INVALID_HANDLE_VALUE);
    _ = c.CloseHandle(h3);
    defer {
        _ = c.DeleteFileW(&f_ignored);
        _ = c.RemoveDirectoryW(&nm_dir);
        _ = c.RemoveDirectoryW(&box);
    }

    var sp_cfg = std.mem.zeroes(c.AsSpotlightConfig);
    sp_cfg.search_files = 1;
    sp_cfg.search_depth = 3;
    sp_cfg.max_index_entries = 1000;
    sp_cfg.path_count = 1;
    @memcpy(sp_cfg.paths[0][0 .. n + box_name.len], box[0 .. n + box_name.len]);

    var cache_file: [512]u16 = std.mem.zeroes([512]u16);
    @memcpy(cache_file[0..n], tmp_root[0..n]);
    const cf_suf = L("aquashell_m7_fi.cache");
    @memcpy(cache_file[n .. n + cf_suf.len], cf_suf);
    defer _ = c.DeleteFileW(&cache_file);

    var built_cnt: c_int = 0;
    var trunc: c.BOOL = 0;
    try testing.expect(c.as_file_index_build_and_save_cache(&sp_cfg, &cache_file, &built_cnt, &trunc) != 0);
    // Only report.docx and 实验报告.pdf (node_modules and its child must be skipped)
    try testing.expectEqual(@as(c_int, 2), built_cnt);

    var reloaded: c.AsFileIndex = undefined;
    c.as_file_index_init(&reloaded);
    defer c.as_file_index_free(&reloaded);
    try testing.expect(c.as_file_index_load_cache(&reloaded, &cache_file) != 0);
    try testing.expectEqual(@as(c_int, 2), reloaded.count);

    var hits: [4]c.AsFileHit = undefined;
    const hcount = c.as_file_index_query(&reloaded, L("report"), &hits, 4);
    try testing.expectEqual(@as(c_int, 1), hcount);
    try testing.expectEqual(@as(c_int, 0), hits[0].highlight_start);
    try testing.expectEqual(@as(c_int, 6), hits[0].highlight_length);

    // Pinyin initials "sybg" matches 实验报告.pdf
    const py_count = c.as_file_index_query(&reloaded, L("sybg"), &hits, 4);
    try testing.expectEqual(@as(c_int, 1), py_count);
    try testing.expectEqual(@as(c_int, 0), hits[0].highlight_start);
    try testing.expectEqual(@as(c_int, 4), hits[0].highlight_length);
}

test "milestone 7 unified spotlight search ranks calculator, pinyin apps, commands, and files" {
    const pinyin_bin = @embedFile("pinyin_bin");
    try testing.expect(c.as_pinyin_init_from_memory(pinyin_bin.ptr, pinyin_bin.len) != 0);
    defer c.as_pinyin_shutdown();

    var apps: [2]c.AsAppEntry = std.mem.zeroes([2]c.AsAppEntry);
    var keys: [2]c.AsPinyinKey = undefined;
    @memcpy(apps[0].id[0..11], L("exe:notepad"));
    @memcpy(apps[0].name[0..3], L("记事本"));
    @memcpy(apps[1].id[0..8], L("exe:edge"));
    @memcpy(apps[1].name[0..14], L("Microsoft Edge"));
    c.as_pinyin_build_key(&apps[0].name, &keys[0]);
    c.as_pinyin_build_key(&apps[1].name, &keys[1]);

    var recent: c.AsRecentConfig = std.mem.zeroes(c.AsRecentConfig);
    var res: [10]c.AsSpotlightResult = undefined;

    // 1. Calculator expression ranks first
    const n_calc = c.as_spotlight_search(L("12*8+3"), 1, &apps, &keys, 2, &recent, null, &res, 10);
    try testing.expectEqual(@as(c_int, 1), n_calc);
    try testing.expectEqual(@as(c_uint, c.AS_SR_CALCULATOR), res[0].kind);
    try testing.expectEqualSlices(u16, L("99"), std.mem.sliceTo(&res[0].calc_value, 0));

    // 2. Pinyin initials "jsb" matches 记事本
    const n_app = c.as_spotlight_search(L("jsb"), 1, &apps, &keys, 2, &recent, null, &res, 10);
    try testing.expect(n_app >= 1);
    try testing.expectEqual(@as(c_uint, c.AS_SR_APP), res[0].kind);
    try testing.expectEqualSlices(u16, L("记事本"), std.mem.sliceTo(&res[0].title, 0));

    // 3. Command alias "sleep" matches 睡眠
    const n_cmd = c.as_spotlight_search(L("sleep"), 1, &apps, &keys, 2, &recent, null, &res, 10);
    try testing.expect(n_cmd >= 1);
    try testing.expectEqual(@as(c_uint, c.AS_SR_COMMAND), res[0].kind);
    try testing.expectEqual(@as(c_uint, c.AS_SP_CMD_SLEEP), res[0].command_id);
}





test "milestone 8 CLI parses --panel-settings with optional page" {
    const argv_a = [_][*:0]const u16{ L("AquaShell.exe"), L("--panel-settings"), L("search") };
    const a = c.as_cli_parse(@intCast(argv_a.len), @ptrCast(&argv_a));
    try testing.expect(a.panel_settings != 0);
    try testing.expectEqualStrings("search", std.mem.sliceTo(&a.panel_settings_page, 0));
    try testing.expect(a.unknown_arg == 0);

    const argv_b = [_][*:0]const u16{ L("AquaShell.exe"), L("--panel-settings") };
    const b = c.as_cli_parse(@intCast(argv_b.len), @ptrCast(&argv_b));
    try testing.expect(b.panel_settings != 0);
    try testing.expectEqual(@as(u8, 0), b.panel_settings_page[0]);
}

test "milestone 8 settings page routing covers all six pages and aliases" {
    try testing.expectEqual(@as(c_int, c.AS_SETTINGS_PAGE_GENERAL), @as(c_int, @intCast(c.as_settings_parse_page(null))));
    try testing.expectEqual(@as(c_int, c.AS_SETTINGS_PAGE_DOCK), @as(c_int, @intCast(c.as_settings_parse_page("Dock"))));
    try testing.expectEqual(@as(c_int, c.AS_SETTINGS_PAGE_MENUBAR), @as(c_int, @intCast(c.as_settings_parse_page("menu"))));
    try testing.expectEqual(@as(c_int, c.AS_SETTINGS_PAGE_LAUNCHPAD), @as(c_int, @intCast(c.as_settings_parse_page("launchpad"))));
    try testing.expectEqual(@as(c_int, c.AS_SETTINGS_PAGE_SEARCH), @as(c_int, @intCast(c.as_settings_parse_page("spotlight"))));
    try testing.expectEqual(@as(c_int, c.AS_SETTINGS_PAGE_ABOUT), @as(c_int, @intCast(c.as_settings_parse_page("ABOUT"))));
    try testing.expectEqual(@as(c_int, c.AS_SETTINGS_PAGE_GENERAL), @as(c_int, @intCast(c.as_settings_parse_page("bogus"))));
    var i: c_int = 0;
    while (i < c.AS_SETTINGS_PAGE_COUNT) : (i += 1) {
        const name = c.as_settings_page_name(@intCast(i));
        try testing.expectEqual(i, @as(c_int, @intCast(c.as_settings_parse_page(name))));
    }
}

test "menu bar and control center layouts reorder, hide and keep hidden items placeable" {
    var cfg: c.AsConfig = undefined;
    c.as_config_init_defaults(&cfg);
    var n_catalog: c_int = 0;
    const catalog = c.as_settings_menubar_catalog(&n_catalog);
    var ids: [16][*c]const u8 = undefined;
    var visible: [16]c.BOOL = undefined;

    const n = c.as_settings_item_layout(&cfg.menu_bar.items, cfg.menu_bar.item_count, catalog, n_catalog, &ids, &visible);
    try testing.expectEqual(n_catalog, n);
    try testing.expectEqualStrings("input", std.mem.sliceTo(ids[0], 0));
    try testing.expectEqualStrings("clock", std.mem.sliceTo(ids[6], 0));
    try testing.expect(visible[6] != 0 and visible[7] == 0);

    // Clock to the far left, then show the hidden Bluetooth item right after it.
    c.as_settings_item_move(&ids, &visible, n, 6, 0);
    try testing.expectEqualStrings("bluetooth", std.mem.sliceTo(ids[7], 0));
    visible[7] = 1;
    c.as_settings_item_move(&ids, &visible, n, 7, 1);
    c.as_settings_item_apply(&cfg.menu_bar.items, &cfg.menu_bar.item_count, c.AS_MAX_MENUBAR_ITEMS, &ids, &visible, n);
    try testing.expectEqual(@as(c_int, 8), cfg.menu_bar.item_count);
    try testing.expectEqualStrings("clock", std.mem.sliceTo(&cfg.menu_bar.items[0], 0));
    try testing.expectEqualStrings("bluetooth", std.mem.sliceTo(&cfg.menu_bar.items[1], 0));
    try testing.expectEqualStrings("input", std.mem.sliceTo(&cfg.menu_bar.items[2], 0));

    var n_cc: c_int = 0;
    const cc = c.as_settings_cc_catalog(&n_cc);
    const m = c.as_settings_item_layout(&cfg.menu_bar.cc_modules, cfg.menu_bar.cc_module_count, cc, n_cc, &ids, &visible);
    visible[3] = 0;
    c.as_settings_item_move(&ids, &visible, m, 5, 0);
    c.as_settings_item_apply(&cfg.menu_bar.cc_modules, &cfg.menu_bar.cc_module_count, c.AS_MAX_CC_MODULES, &ids, &visible, m);
    try testing.expectEqual(@as(c_int, 5), cfg.menu_bar.cc_module_count);
    try testing.expectEqualStrings("volume", std.mem.sliceTo(&cfg.menu_bar.cc_modules[0], 0));
    try testing.expectEqualStrings("focus", std.mem.sliceTo(&cfg.menu_bar.cc_modules[3], 0));
    try testing.expectEqualStrings("brightness", std.mem.sliceTo(&cfg.menu_bar.cc_modules[4], 0));
}

test "old menu bar configs gain input and settings items once and control center order round-trips" {
    const alloc = testing.allocator;
    const cfg = try alloc.create(c.AsConfig);
    defer alloc.destroy(cfg);
    const reparsed = try alloc.create(c.AsConfig);
    defer alloc.destroy(reparsed);

    const old =
        \\{ "schemaVersion": 1, "menuBar": { "items": ["focus", "volume", "network", "battery", "clock"] } }
    ;
    try testing.expect(c.as_config_parse_json(old.ptr, old.len, cfg) != 0);
    try testing.expectEqual(@as(c_int, 7), cfg.menu_bar.item_count);
    try testing.expectEqualStrings("input", std.mem.sliceTo(&cfg.menu_bar.items[0], 0));
    try testing.expectEqualStrings("settings", std.mem.sliceTo(&cfg.menu_bar.items[5], 0));
    try testing.expectEqualStrings("clock", std.mem.sliceTo(&cfg.menu_bar.items[6], 0));

    _ = c.as_settings_toggle_menubar_item(&cfg.menu_bar, "input", 0);
    cfg.menu_bar.cc_module_count = 2;
    @memcpy(cfg.menu_bar.cc_modules[0][0..7], "volume\x00");
    @memcpy(cfg.menu_bar.cc_modules[1][0..5], "wifi\x00");

    const needed = c.as_config_serialize_json(cfg, null, 0);
    const out = try alloc.alloc(u8, needed + 16);
    defer alloc.free(out);
    const written = c.as_config_serialize_json(cfg, out.ptr, out.len);
    try testing.expect(c.as_config_parse_json(out.ptr, written, reparsed) != 0);
    try testing.expectEqual(@as(c_int, 6), reparsed.menu_bar.item_count);
    try testing.expect(c.as_settings_menubar_has_item(&reparsed.menu_bar, "input") == 0);
    try testing.expectEqual(@as(c_int, 2), reparsed.menu_bar.cc_module_count);
    try testing.expectEqualStrings("volume", std.mem.sliceTo(&reparsed.menu_bar.cc_modules[0], 0));
    try testing.expectEqualStrings("wifi", std.mem.sliceTo(&reparsed.menu_bar.cc_modules[1], 0));
}

test "input method label follows language and IME conversion mode" {
    var buf: [8]u16 = undefined;
    c.as_input_label(0x0804, 1, 1, &buf, buf.len);
    try testing.expectEqualSlices(u16, L("中"), std.mem.sliceTo(&buf, 0));
    c.as_input_label(0x0804, 1, 0, &buf, buf.len);
    try testing.expectEqualSlices(u16, L("英"), std.mem.sliceTo(&buf, 0));
    c.as_input_label(0x0804, 0, 0, &buf, buf.len);
    try testing.expectEqualSlices(u16, L("中"), std.mem.sliceTo(&buf, 0));
    c.as_input_label(0x0409, 0, 0, &buf, buf.len);
    try testing.expectEqualSlices(u16, L("EN"), std.mem.sliceTo(&buf, 0));
    c.as_input_label(0x0411, 1, 1, &buf, buf.len);
    try testing.expectEqualSlices(u16, L("あ"), std.mem.sliceTo(&buf, 0));
    c.as_input_label(0x0407, 0, 0, &buf, buf.len);
    try testing.expectEqualSlices(u16, L("DE"), std.mem.sliceTo(&buf, 0));
}

test "milestone 8 about page carries the verbatim Apple non-affiliation notice" {
    const notice = c.as_settings_about_notice_text();
    const expected = L("AquaShell 是一个独立的开源项目，用于在 Windows 上提供接近 macOS 的桌面交互。它与 Apple Inc. 没有任何从属或合作关系。macOS、Mac 和 Apple 是 Apple Inc. 的商标。本应用不包含 Apple 的专有字体、图标或系统组件。");
    const got = std.mem.sliceTo(notice, 0);
    try testing.expectEqualSlices(u16, expected, got);
}

test "milestone 8 settings helpers: menubar items keep canonical order, pins reorder, search paths dedupe" {
    var cfg: c.AsConfig = undefined;
    c.as_config_init_defaults(&cfg);

    try testing.expect(c.as_settings_menubar_has_item(&cfg.menu_bar, "battery") != 0);
    try testing.expect(c.as_settings_toggle_menubar_item(&cfg.menu_bar, "battery", 0) != 0);
    try testing.expect(c.as_settings_menubar_has_item(&cfg.menu_bar, "battery") == 0);
    try testing.expectEqual(@as(c_int, 6), cfg.menu_bar.item_count);
    try testing.expectEqualStrings("network", std.mem.sliceTo(&cfg.menu_bar.items[3], 0));
    _ = c.as_settings_toggle_menubar_item(&cfg.menu_bar, "battery", 1);
    try testing.expectEqual(@as(c_int, 7), cfg.menu_bar.item_count);
    try testing.expectEqualStrings("battery", std.mem.sliceTo(&cfg.menu_bar.items[5], 0));
    try testing.expectEqualStrings("clock", std.mem.sliceTo(&cfg.menu_bar.items[6], 0));

    const first_id = std.mem.sliceTo(&cfg.dock.pinned[0].id, 0);
    var saved: [64]u16 = undefined;
    @memcpy(saved[0..first_id.len], first_id);
    try testing.expectEqual(@as(c_int, 1), c.as_settings_move_pin(&cfg, 0, 1));
    try testing.expectEqualSlices(u16, saved[0..first_id.len], std.mem.sliceTo(&cfg.dock.pinned[1].id, 0));
    const last_pin = cfg.dock.pinned_count - 1;
    try testing.expectEqual(last_pin, c.as_settings_move_pin(&cfg, 1, 99));
    try testing.expectEqual(@as(c_int, 0), c.as_settings_move_pin(&cfg, last_pin, -99));
    try testing.expectEqualSlices(u16, saved[0..first_id.len], std.mem.sliceTo(&cfg.dock.pinned[0].id, 0));

    const n0 = cfg.spotlight.path_count;
    try testing.expect(c.as_settings_add_spotlight_path(&cfg.spotlight, L("D:\\Projects")) != 0);
    try testing.expect(c.as_settings_add_spotlight_path(&cfg.spotlight, L("d:\\projects")) == 0);
    try testing.expectEqual(n0 + 1, cfg.spotlight.path_count);
    try testing.expect(c.as_settings_remove_spotlight_path(&cfg.spotlight, 0) != 0);
    try testing.expectEqual(n0, cfg.spotlight.path_count);
    try testing.expect(c.as_settings_remove_spotlight_path(&cfg.spotlight, 99) == 0);
}

test "milestone 8 runtime status file roundtrips hotkeys, counts, and UTF-8 paths" {
    var tmp_dir: [512]u16 = undefined;
    const n = c.GetTempPathW(@intCast(tmp_dir.len), &tmp_dir);
    try testing.expect(n > 0);
    var path_buf: [600]u16 = undefined;
    const suffix = L("aquashell-m8-runtime-status.txt");
    @memcpy(path_buf[0..n], tmp_dir[0..n]);
    @memcpy(path_buf[n .. n + suffix.len], suffix);
    path_buf[n + suffix.len] = 0;
    const path: [*:0]const u16 = @ptrCast(&path_buf);

    var st: c.AsRuntimeStatus = std.mem.zeroes(c.AsRuntimeStatus);
    @memcpy(st.active_spotlight_hotkey[0..10], "Ctrl+Space");
    @memcpy(st.active_launchpad_hotkey[0..10], "Ctrl+Alt+L");
    @memcpy(st.active_notes_hotkey[0..5], "Alt+N");
    const bak = L("C:\\用户\\配置.json.bak");
    @memcpy(st.corrupt_backup[0..bak.len], bak);
    st.catalog_count = 223;
    st.file_index_count = 3418;
    st.file_index_truncated = 1;
    try testing.expect(c.as_settings_write_runtime_status(path, &st) != 0);

    var back: c.AsRuntimeStatus = undefined;
    try testing.expect(c.as_settings_read_runtime_status(path, &back) != 0);
    try testing.expectEqualStrings("Ctrl+Space", std.mem.sliceTo(&back.active_spotlight_hotkey, 0));
    try testing.expectEqualStrings("Ctrl+Alt+L", std.mem.sliceTo(&back.active_launchpad_hotkey, 0));
    try testing.expectEqualStrings("Alt+N", std.mem.sliceTo(&back.active_notes_hotkey, 0));
    try testing.expectEqualSlices(u16, bak, std.mem.sliceTo(&back.corrupt_backup, 0));
    try testing.expectEqual(@as(c_int, 223), back.catalog_count);
    try testing.expectEqual(@as(c_int, 3418), back.file_index_count);
    try testing.expect(back.file_index_truncated != 0);
    _ = c.DeleteFileW(path);
}

test "milestone 9 fullscreen classification handles D3D QUNS, borderless games, F11, maximized, cloaked & tool overlays" {
    // Exclusive D3D game (QUNS) -> always fullscreen
    try testing.expect(c.as_fullscreen_classify_window(0, c.WS_OVERLAPPEDWINDOW, 0, 0, 1, 0) != 0);
    // Borderless fullscreen game or browser F11 (WS_POPUP, no WS_CAPTION, covers monitor) -> fullscreen
    try testing.expect(c.as_fullscreen_classify_window(0, c.WS_POPUP, 0, 1, 0, 0) != 0);
    // Maximized normal desktop app with WS_CAPTION covering monitor (e.g. auto-hide dock + disabled menubar) -> NOT fullscreen
    try testing.expect(c.as_fullscreen_classify_window(1, c.WS_OVERLAPPEDWINDOW, 0, 1, 0, 0) == 0);
    // Cloaked UWP/other-desktop window -> NOT fullscreen
    try testing.expect(c.as_fullscreen_classify_window(0, c.WS_POPUP, 0, 1, 0, 2) == 0);
    // Floating tool-window overlay (e.g. screenshot tool) without D3D QUNS -> NOT fullscreen
    try testing.expect(c.as_fullscreen_classify_window(0, c.WS_POPUP, c.WS_EX_TOOLWINDOW, 1, 0, 0) == 0);
    // Non-covering regular window -> NOT fullscreen
    try testing.expect(c.as_fullscreen_classify_window(0, c.WS_POPUP, 0, 0, 0, 0) == 0);
}

test "milestone 9 multi-monitor mixed DPI selection, cursor follow, negative coords, unplug fallback (F-AC3) & clamp" {
    var mons: [2]c.AsMonitorDesc = std.mem.zeroes([2]c.AsMonitorDesc);
    // Primary: 2560x1440 @ 150% DPI (144)
    mons[0].bounds = .{ .left = 0, .top = 0, .right = 2560, .bottom = 1440 };
    mons[0].work = .{ .left = 0, .top = 0, .right = 2560, .bottom = 1400 };
    mons[0].dpi = 144;
    mons[0].is_primary = 1;
    mons[0].valid = 1;
    // Secondary to the LEFT (negative X coords!): 1920x1080 @ 100% DPI (96)
    mons[1].bounds = .{ .left = -1920, .top = 0, .right = 0, .bottom = 1080 };
    mons[1].work = .{ .left = -1920, .top = 0, .right = 0, .bottom = 1040 };
    mons[1].dpi = 96;
    mons[1].is_primary = 0;
    mons[1].valid = 1;

    // Primary mode always selects primary regardless of cursor position
    try testing.expectEqual(@as(c_int, 0), c.as_monitor_pick_index(&mons, 2, c.AS_MONITOR_PRIMARY, .{ .x = -500, .y = 300 }, 1));
    // Cursor-follow selects secondary (100% DPI) when cursor is on left monitor
    try testing.expectEqual(@as(c_int, 1), c.as_monitor_pick_index(&mons, 2, c.AS_MONITOR_CURSOR, .{ .x = -500, .y = 300 }, 0));
    // Cursor moves back to primary (150% DPI)
    try testing.expectEqual(@as(c_int, 0), c.as_monitor_pick_index(&mons, 2, c.AS_MONITOR_CURSOR, .{ .x = 800, .y = 600 }, 1));

    // Secondary monitor unplugged while Dock was on it (prev_index=1) -> must snap back to primary (0)
    mons[1].valid = 0;
    try testing.expectEqual(@as(c_int, 0), c.as_monitor_pick_index(&mons, 2, c.AS_MONITOR_CURSOR, .{ .x = -500, .y = 300 }, 1));

    // Off-screen rect clamping keeps bar strictly inside primary monitor bounds
    const offscreen = c.RECT{ .left = -800, .top = -40, .right = -200, .bottom = 2 };
    const clamped = c.as_monitor_clamp_rect(offscreen, mons[0].bounds);
    try testing.expectEqual(@as(c_long, 0), clamped.left);
    try testing.expectEqual(@as(c_long, 0), clamped.top);
    try testing.expectEqual(@as(c_long, 600), clamped.right);
    try testing.expectEqual(@as(c_long, 42), clamped.bottom);
}

test "milestone 9 virtual desktop GUID check & safe null-hwnd handling" {
    const empty_g: c.GUID = std.mem.zeroes(c.GUID);
    try testing.expect(c.as_vdesk_guid_is_empty(&empty_g) != 0);
    var non_empty: c.GUID = std.mem.zeroes(c.GUID);
    non_empty.Data1 = 0x12345678;
    try testing.expect(c.as_vdesk_guid_is_empty(&non_empty) == 0);
    try testing.expect(c.as_vdesk_is_window_on_other_desktop(null, null) == 0);
}

test "tray stable key generation, GUID formatting, disambiguation & display name" {
    var key: [160]u16 = std.mem.zeroes([160]u16);
    c.as_tray_make_base_key(L("C:\\Program Files\\Tencent\\Weixin\\Weixin.exe"), 0, null, 1, &key, key.len);
    try testing.expectEqualSlices(u16, L("weixin.exe|u:1"), std.mem.sliceTo(&key, 0));

    const guid = c.GUID{
        .Data1 = 0x7820AE78,
        .Data2 = 0x23E3,
        .Data3 = 0x4229,
        .Data4 = .{ 0x82, 0xC1, 0xE4, 0x1C, 0xB6, 0x7D, 0x5B, 0x9C },
    };
    c.as_tray_make_base_key(L("C:\\Windows\\System32\\SecurityHealthSystray.exe"), 1, &guid, 0, &key, key.len);
    try testing.expectEqualSlices(
        u16,
        L("securityhealthsystray.exe|g:{7820AE78-23E3-4229-82C1-E41CB67D5B9C}"),
        std.mem.sliceTo(&key, 0),
    );

    c.as_tray_make_base_key(L(""), 0, null, 7, &key, key.len);
    try testing.expectEqualSlices(u16, L("unknown|u:7"), std.mem.sliceTo(&key, 0));

    // Disambiguation for duplicate exe + uID
    const existing1 = [_][*c]const u16{ L("weixin.exe|u:1") };
    var out: [160]u16 = std.mem.zeroes([160]u16);
    c.as_tray_disambiguate_key(L("weixin.exe|u:1"), @ptrCast(&existing1), 1, &out, out.len);
    try testing.expectEqualSlices(u16, L("weixin.exe|u:1#2"), std.mem.sliceTo(&out, 0));

    const existing2 = [_][*c]const u16{ L("weixin.exe|u:1"), L("weixin.exe|u:1#2") };
    c.as_tray_disambiguate_key(L("weixin.exe|u:1"), @ptrCast(&existing2), 2, &out, out.len);
    try testing.expectEqualSlices(u16, L("weixin.exe|u:1#3"), std.mem.sliceTo(&out, 0));

    // Display name extracts first non-empty line or falls back to exe basename
    var name: [96]u16 = std.mem.zeroes([96]u16);
    c.as_tray_display_name(L("\r\n  Tailscale  \r\nConnected"), L("C:\\Apps\\tailscale-ipn.exe"), &name, name.len);
    try testing.expectEqualSlices(u16, L("Tailscale"), std.mem.sliceTo(&name, 0));

    c.as_tray_display_name(L("   "), L("C:\\Apps\\Weixin.exe"), &name, name.len);
    try testing.expectEqualSlices(u16, L("Weixin.exe"), std.mem.sliceTo(&name, 0));
}

test "tray layout merge preserves order, non-running items, placement modes, and prunes oldest at capacity" {
    const alloc = testing.allocator;
    const layout = try alloc.alloc(c.AsTrayLayoutItem, c.AS_MAX_TRAY_LAYOUT);
    defer alloc.free(layout);
    @memset(std.mem.sliceAsBytes(layout), 0);

    // Seed with 2 persisted entries: A (not running), B (will run, hidden=true)
    _ = c.lstrcpynW(&layout[0].key, L("offline.exe|u:0"), 160);
    _ = c.lstrcpynW(&layout[0].name, L("Offline"), 96);
    layout[0].hidden = 0;
    @memcpy(layout[0].last_seen[0..10], "2026-11-01");

    _ = c.lstrcpynW(&layout[1].key, L("weixin.exe|u:1"), 160);
    _ = c.lstrcpynW(&layout[1].name, L("Weixin"), 96);
    layout[1].hidden = 1;
    @memcpy(layout[1].last_seen[0..10], "2026-11-29");
    var count: c_int = 2;

    var running: [2]c.AsTrayRunningInfo = std.mem.zeroes([2]c.AsTrayRunningInfo);
    _ = c.lstrcpynW(&running[0].key, L("weixin.exe|u:1"), 160);
    _ = c.lstrcpynW(&running[0].name, L("Weixin"), 96);
    _ = c.lstrcpynW(&running[0].path, L("C:\\Apps\\Weixin.exe"), 260);

    _ = c.lstrcpynW(&running[1].key, L("newapp.exe|u:2"), 160);
    _ = c.lstrcpynW(&running[1].name, L("NewApp"), 96);
    _ = c.lstrcpynW(&running[1].path, L("C:\\Apps\\NewApp.exe"), 260);

    // visibleLeft inserts newapp.exe|u:2 at index 0, keeps offline.exe|u:0, updates weixin.exe|u:1
    try testing.expect(c.as_tray_layout_merge(layout.ptr, &count, c.AS_MAX_TRAY_LAYOUT, "visibleLeft", &running, 2, "2026-11-30") != 0);
    try testing.expectEqual(@as(c_int, 3), count);
    try testing.expectEqualSlices(u16, L("newapp.exe|u:2"), std.mem.sliceTo(&layout[0].key, 0));
    try testing.expectEqual(@as(c.BOOL, 0), layout[0].hidden);
    try testing.expectEqualSlices(u16, L("offline.exe|u:0"), std.mem.sliceTo(&layout[1].key, 0));
    try testing.expectEqualSlices(u16, L("weixin.exe|u:1"), std.mem.sliceTo(&layout[2].key, 0));
    try testing.expectEqual(@as(c.BOOL, 1), layout[2].hidden);
    try testing.expectEqualStrings("2026-11-30", std.mem.sliceTo(&layout[2].last_seen, 0));

    // Re-running identical merge returns FALSE (no redundant config rewrite)
    try testing.expect(c.as_tray_layout_merge(layout.ptr, &count, c.AS_MAX_TRAY_LAYOUT, "visibleLeft", &running, 2, "2026-11-30") == 0);

    // Dynamic tooltip change on an already-named entry does not churn config
    _ = c.lstrcpynW(&running[0].name, L("Weixin 44.2%"), 96);
    try testing.expect(c.as_tray_layout_merge(layout.ptr, &count, c.AS_MAX_TRAY_LAYOUT, "visibleLeft", &running, 2, "2026-11-30") == 0);
    try testing.expectEqualSlices(u16, L("Weixin"), std.mem.sliceTo(&layout[2].name, 0));

    // hidden placement appends with hidden=TRUE
    var running2: [1]c.AsTrayRunningInfo = std.mem.zeroes([1]c.AsTrayRunningInfo);
    _ = c.lstrcpynW(&running2[0].key, L("bg.exe|u:5"), 160);
    _ = c.lstrcpynW(&running2[0].name, L("BG"), 96);
    try testing.expect(c.as_tray_layout_merge(layout.ptr, &count, c.AS_MAX_TRAY_LAYOUT, "hidden", &running2, 1, "2026-11-30") != 0);
    try testing.expectEqual(@as(c_int, 4), count);
    try testing.expectEqualSlices(u16, L("bg.exe|u:5"), std.mem.sliceTo(&layout[3].key, 0));
    try testing.expectEqual(@as(c.BOOL, 1), layout[3].hidden);

    // Pruning when at max_items=4: adding 5th running icon evicts oldest non-running ("offline.exe|u:0", 2026-11-01)
    var running3: [1]c.AsTrayRunningInfo = std.mem.zeroes([1]c.AsTrayRunningInfo);
    _ = c.lstrcpynW(&running3[0].key, L("fifth.exe|u:9"), 160);
    _ = c.lstrcpynW(&running3[0].name, L("Fifth"), 96);
    try testing.expect(c.as_tray_layout_merge(layout.ptr, &count, 4, "visibleLeft", &running3, 1, "2026-11-30") != 0);
    try testing.expectEqual(@as(c_int, 4), count);
    for (0..@as(usize, @intCast(count))) |i| {
        try testing.expect(!std.mem.eql(u16, L("offline.exe|u:0"), std.mem.sliceTo(&layout[i].key, 0)));
    }

    // Zone ordering splits bar vs hidden in visual left-to-right order
    const run_keys = [_][*c]const u16{ L("weixin.exe|u:1"), L("newapp.exe|u:2"), L("bg.exe|u:5"), L("fifth.exe|u:9") };
    var bar_idx: [8]c_int = undefined;
    var hid_idx: [8]c_int = undefined;
    var bar_n: c_int = 0;
    var hid_n: c_int = 0;
    const placed = c.as_tray_layout_order_zones(layout.ptr, count, "visibleLeft", @ptrCast(&run_keys), 4, &bar_idx, &bar_n, &hid_idx, &hid_n);
    try testing.expectEqual(@as(c_int, 4), placed);
    try testing.expectEqual(@as(c_int, 2), bar_n);
    try testing.expectEqual(@as(c_int, 2), hid_n);
    // Visual left-to-right in layout: fifth (run 3), newapp (run 1) in bar; weixin (run 0), bg (run 2) in hidden
    try testing.expectEqual(@as(c_int, 3), bar_idx[0]);
    try testing.expectEqual(@as(c_int, 1), bar_idx[1]);
    try testing.expectEqual(@as(c_int, 0), hid_idx[0]);
    try testing.expectEqual(@as(c_int, 2), hid_idx[1]);
}

test "config JSON round-trip preserves menuBar.trayLayout and normalizes trayNewIconPlacement" {
    const alloc = testing.allocator;
    const cfg = try alloc.create(c.AsConfig);
    defer alloc.destroy(cfg);
    const reparsed = try alloc.create(c.AsConfig);
    defer alloc.destroy(reparsed);

    const sample =
        \\{
        \\  "schemaVersion": 1,
        \\  "menuBar": {
        \\    "trayIcons": true,
        \\    "trayNewIconPlacement": "hidden",
        \\    "trayLayout": [
        \\      { "key": "nvcontainer.exe|u:0", "name": "NVIDIA", "path": "C:\\Program Files\\NVIDIA\\nvcontainer.exe", "hidden": true, "lastSeen": "2026-11-30" },
        \\      { "key": "weixin.exe|u:1", "name": "Weixin", "path": "C:\\Apps\\Weixin.exe", "hidden": false, "lastSeen": "2026-11-30" },
        \\      { "key": "WEIXIN.EXE|u:1", "name": "Dup", "path": "", "hidden": true, "lastSeen": "2026-11-29" }
        \\    ]
        \\  }
        \\}
    ;

    try testing.expect(c.as_config_parse_json(sample.ptr, sample.len, cfg) != 0);
    try testing.expectEqualStrings("hidden", std.mem.sliceTo(&cfg.menu_bar.tray_new_icon_placement, 0));
    try testing.expectEqual(@as(c_int, 2), cfg.menu_bar.tray_layout_count); // duplicate removed
    try testing.expectEqualSlices(u16, L("nvcontainer.exe|u:0"), std.mem.sliceTo(&cfg.menu_bar.tray_layout[0].key, 0));
    try testing.expectEqual(@as(c.BOOL, 1), cfg.menu_bar.tray_layout[0].hidden);
    try testing.expectEqualSlices(u16, L("weixin.exe|u:1"), std.mem.sliceTo(&cfg.menu_bar.tray_layout[1].key, 0));
    try testing.expectEqual(@as(c.BOOL, 0), cfg.menu_bar.tray_layout[1].hidden);

    const needed = c.as_config_serialize_json(cfg, null, 0);
    const out = try alloc.alloc(u8, needed + 16);
    defer alloc.free(out);
    const written = c.as_config_serialize_json(cfg, out.ptr, out.len);
    try testing.expect(written > 0);

    try testing.expect(c.as_config_parse_json(out.ptr, written, reparsed) != 0);
    try testing.expectEqualStrings("hidden", std.mem.sliceTo(&reparsed.menu_bar.tray_new_icon_placement, 0));
    try testing.expectEqual(@as(c_int, 2), reparsed.menu_bar.tray_layout_count);
    try testing.expectEqualSlices(u16, L("nvcontainer.exe|u:0"), std.mem.sliceTo(&reparsed.menu_bar.tray_layout[0].key, 0));
    try testing.expectEqualSlices(u16, L("NVIDIA"), std.mem.sliceTo(&reparsed.menu_bar.tray_layout[0].name, 0));
    try testing.expectEqual(@as(c.BOOL, 1), reparsed.menu_bar.tray_layout[0].hidden);
    try testing.expectEqualStrings("2026-11-30", std.mem.sliceTo(&reparsed.menu_bar.tray_layout[0].last_seen, 0));
    try testing.expectEqualSlices(u16, L("weixin.exe|u:1"), std.mem.sliceTo(&reparsed.menu_bar.tray_layout[1].key, 0));
    try testing.expectEqual(@as(c.BOOL, 0), reparsed.menu_bar.tray_layout[1].hidden);

    // Invalid placement normalizes to visibleLeft
    const bad = "{ \"menuBar\": { \"trayNewIconPlacement\": \"bogus\" } }";
    try testing.expect(c.as_config_parse_json(bad.ptr, bad.len, reparsed) != 0);
    try testing.expectEqualStrings("visibleLeft", std.mem.sliceTo(&reparsed.menu_bar.tray_new_icon_placement, 0));

    // Settings move / toggle / running key lookup helpers
    try testing.expectEqual(@as(c_int, 1), c.as_tray_layout_move(&cfg.menu_bar, 0, 1));
    try testing.expectEqualSlices(u16, L("weixin.exe|u:1"), std.mem.sliceTo(&cfg.menu_bar.tray_layout[0].key, 0));
    try testing.expect(c.as_tray_layout_set_hidden(&cfg.menu_bar, 0, 1) != 0);
    try testing.expectEqual(@as(c.BOOL, 1), cfg.menu_bar.tray_layout[0].hidden);
    try testing.expect(c.as_tray_layout_is_key_in_list(L("a.exe|u:1\tweixin.exe|u:1\tb.exe|u:2"), L("WEIXIN.EXE|u:1")) != 0);
    try testing.expect(c.as_tray_layout_is_key_in_list(L("a.exe|u:1\tweixin.exe|u:1"), L("weixin.exe|u:2")) == 0);
}

test "tray delayed-down click synthesis: single, double, triple, drag suppress, and Alt suppress" {
    var synth: c.AsTrayClickSynth = undefined;
    c.as_tray_click_reset(&synth);

    var seq: c.AsTrayClickSeq = undefined;
    const pt = c.POINT{ .x = 1200, .y = 14 };

    // 1. v4 single click -> LBUTTONDOWN, LBUTTONUP, NIN_SELECT
    c.as_tray_click_lbutton_down(&synth, 10, 4, 0, pt, 1000);
    c.as_tray_click_lbutton_up(&synth, 10, 4, pt, 1080, 500, 4, 4, &seq);
    try testing.expectEqual(@as(c_int, 3), seq.count);
    try testing.expectEqual(@as(c.BOOL, 0), seq.is_double_click);
    try testing.expectEqual(@as(c.UINT, c.WM_LBUTTONDOWN), seq.events[0]);
    try testing.expectEqual(@as(c.UINT, c.WM_LBUTTONUP), seq.events[1]);
    try testing.expectEqual(@as(c.UINT, c.NIN_SELECT), seq.events[2]);

    // 2. Second click within 500 ms & 4 px -> WM_LBUTTONDBLCLK, WM_LBUTTONUP (no NIN_SELECT)
    c.as_tray_click_lbutton_down(&synth, 10, 4, 0, pt, 1200);
    c.as_tray_click_lbutton_up(&synth, 10, 4, c.POINT{ .x = 1202, .y = 15 }, 1250, 500, 4, 4, &seq);
    try testing.expectEqual(@as(c_int, 2), seq.count);
    try testing.expectEqual(@as(c.BOOL, 1), seq.is_double_click);
    try testing.expectEqual(@as(c.UINT, c.WM_LBUTTONDBLCLK), seq.events[0]);
    try testing.expectEqual(@as(c.UINT, c.WM_LBUTTONUP), seq.events[1]);

    // 3. Rapid 3rd click starts fresh single click (not another double-click)
    c.as_tray_click_lbutton_down(&synth, 10, 4, 0, pt, 1300);
    c.as_tray_click_lbutton_up(&synth, 10, 4, pt, 1340, 500, 4, 4, &seq);
    try testing.expectEqual(@as(c_int, 3), seq.count);
    try testing.expectEqual(@as(c.BOOL, 0), seq.is_double_click);

    // 4. v0 single click -> LBUTTONDOWN, LBUTTONUP (no NIN_SELECT)
    c.as_tray_click_lbutton_down(&synth, 20, 0, 0, pt, 2000);
    c.as_tray_click_lbutton_up(&synth, 20, 0, pt, 2050, 500, 4, 4, &seq);
    try testing.expectEqual(@as(c_int, 2), seq.count);
    try testing.expectEqual(@as(c.UINT, c.WM_LBUTTONDOWN), seq.events[0]);
    try testing.expectEqual(@as(c.UINT, c.WM_LBUTTONUP), seq.events[1]);

    // 5. Drag suppress -> zero events on release
    c.as_tray_click_lbutton_down(&synth, 10, 4, 0, pt, 3000);
    c.as_tray_click_suppress(&synth);
    c.as_tray_click_lbutton_up(&synth, 10, 4, pt, 3090, 500, 4, 4, &seq);
    try testing.expectEqual(@as(c_int, 0), seq.count);

    // 6. Alt+click -> zero events on release
    c.as_tray_click_lbutton_down(&synth, 10, 4, 1, pt, 4000);
    c.as_tray_click_lbutton_up(&synth, 10, 4, pt, 4060, 500, 4, 4, &seq);
    try testing.expectEqual(@as(c_int, 0), seq.count);

    // 7. Clear serial mid-press (NIM_DELETE) -> zero events
    c.as_tray_click_lbutton_down(&synth, 30, 4, 0, pt, 5000);
    c.as_tray_click_clear_serial(&synth, 30);
    c.as_tray_click_lbutton_up(&synth, 30, 4, pt, 5050, 500, 4, 4, &seq);
    try testing.expectEqual(@as(c_int, 0), seq.count);
}

test "tray drag state machine: thresholds, bar insertion, chevron spring-load, hide below, popover, and cancel" {
    var geom: c.AsTrayDragGeom = std.mem.zeroes(c.AsTrayDragGeom);
    geom.dpi = 96;
    geom.bar_rect = c.RECT{ .left = 0, .top = 0, .right = 1920, .bottom = 28 };
    geom.has_chevron = 1;
    geom.chevron_rect = c.RECT{ .left = 1000, .top = 0, .right = 1022, .bottom = 28 };
    geom.bar_slot_count = 4;
    // 4 bar slots L->R: [1022..1048], [1048..1074], [1074..1100], [1100..1126]
    geom.bar_slot_rects[0] = c.RECT{ .left = 1022, .top = 0, .right = 1048, .bottom = 28 };
    geom.bar_slot_rects[1] = c.RECT{ .left = 1048, .top = 0, .right = 1074, .bottom = 28 };
    geom.bar_slot_rects[2] = c.RECT{ .left = 1074, .top = 0, .right = 1100, .bottom = 28 };
    geom.bar_slot_rects[3] = c.RECT{ .left = 1100, .top = 0, .right = 1126, .bottom = 28 };

    var st: c.AsTrayDragState = undefined;
    var step: c.AsTrayDragStep = undefined;
    var res: c.AsTrayDragResult = undefined;

    // 1. Direct drag threshold = 6 dp at 96 DPI: 5 px stays PRESSED, 6 px activates
    c.as_tray_drag_press(&st, c.AS_TRAY_DRAG_SRC_BAR, 1, L("d.exe|u:1"), 3, -1, 0, c.POINT{ .x = 1113, .y = 14 }, 1000);
    c.as_tray_drag_move(&st, c.POINT{ .x = 1108, .y = 14 }, 1020, &geom, &step);
    try testing.expectEqual(@as(c.AsTrayDragPhase, c.AS_TRAY_DRAG_PRESSED), st.phase);
    try testing.expectEqual(@as(c.BOOL, 0), step.started_drag);

    c.as_tray_drag_move(&st, c.POINT{ .x = 1107, .y = 14 }, 1040, &geom, &step);
    try testing.expectEqual(@as(c.AsTrayDragPhase, c.AS_TRAY_DRAG_ACTIVE), st.phase);
    try testing.expectEqual(@as(c.BOOL, 1), step.started_drag);
    try testing.expectEqual(@as(c.AsTrayDropTarget, c.AS_TRAY_DROP_BAR), st.drop_target);
    try testing.expectEqual(@as(c_int, 3), st.bar_insert_idx);

    // Move across 2 slots left -> between slot 0 (center 1035) and slot 1 (center 1061)
    c.as_tray_drag_move(&st, c.POINT{ .x = 1050, .y = 14 }, 1080, &geom, &step);
    try testing.expectEqual(@as(c.AsTrayDropTarget, c.AS_TRAY_DROP_BAR), st.drop_target);
    try testing.expectEqual(@as(c_int, 1), st.bar_insert_idx);

    // Move onto chevron -> AS_TRAY_DROP_CHEVRON; after 400 ms spring-loads
    c.as_tray_drag_move(&st, c.POINT{ .x = 1010, .y = 14 }, 1200, &geom, &step);
    try testing.expectEqual(@as(c.AsTrayDropTarget, c.AS_TRAY_DROP_CHEVRON), st.drop_target);
    try testing.expectEqual(@as(c.BOOL, 0), c.as_tray_drag_poll_spring_load(&st, 1599, &geom));
    try testing.expectEqual(@as(c.BOOL, 1), c.as_tray_drag_poll_spring_load(&st, 1600, &geom));
    try testing.expectEqual(@as(c.BOOL, 0), c.as_tray_drag_poll_spring_load(&st, 1700, &geom)); // fires once

    // Drag downward > 24 dp below menu bar (28 + 24 = 52) -> AS_TRAY_DROP_HIDE_BELOW
    c.as_tray_drag_move(&st, c.POINT{ .x = 1080, .y = 53 }, 1800, &geom, &step);
    try testing.expectEqual(@as(c.AsTrayDropTarget, c.AS_TRAY_DROP_HIDE_BELOW), st.drop_target);

    // Drag into open overflow popover -> AS_TRAY_DROP_OVERFLOW
    geom.overflow_open = 1;
    geom.overflow_rect = c.RECT{ .left = 980, .top = 32, .right = 1080, .bottom = 82 };
    geom.overflow_cols = 2;
    geom.overflow_cell_count = 2;
    geom.overflow_cell_rects[0] = c.RECT{ .left = 988, .top = 40, .right = 1022, .bottom = 74 };
    geom.overflow_cell_rects[1] = c.RECT{ .left = 1022, .top = 40, .right = 1056, .bottom = 74 };
    c.as_tray_drag_move(&st, c.POINT{ .x = 1015, .y = 55 }, 1900, &geom, &step);
    try testing.expectEqual(@as(c.AsTrayDropTarget, c.AS_TRAY_DROP_OVERFLOW), st.drop_target);
    try testing.expectEqual(@as(c_int, 1), st.overflow_insert_idx);

    // Esc cancel produces committed=0, canceled=1
    c.as_tray_drag_cancel(&st, &res);
    try testing.expectEqual(@as(c.BOOL, 0), res.committed);
    try testing.expectEqual(@as(c.BOOL, 1), res.canceled);

    // 2. Hold >= 350 ms lowers threshold to 3 dp
    c.as_tray_drag_press(&st, c.AS_TRAY_DRAG_SRC_BAR, 2, L("b.exe|u:1"), 1, -1, 0, c.POINT{ .x = 1060, .y = 14 }, 2000);
    c.as_tray_drag_move(&st, c.POINT{ .x = 1063, .y = 14 }, 2100, &geom, &step);
    try testing.expectEqual(@as(c.AsTrayDragPhase, c.AS_TRAY_DRAG_PRESSED), st.phase);
    c.as_tray_drag_move(&st, c.POINT{ .x = 1063, .y = 14 }, 2360, &geom, &step);
    try testing.expectEqual(@as(c.AsTrayDragPhase, c.AS_TRAY_DRAG_ACTIVE), st.phase);

    // 3. Alt+drag lowers threshold to 2 dp
    c.as_tray_drag_press(&st, c.AS_TRAY_DRAG_SRC_BAR, 3, L("a.exe|u:1"), 0, -1, 1, c.POINT{ .x = 1035, .y = 14 }, 3000);
    c.as_tray_drag_move(&st, c.POINT{ .x = 1037, .y = 14 }, 3010, &geom, &step);
    try testing.expectEqual(@as(c.AsTrayDragPhase, c.AS_TRAY_DRAG_ACTIVE), st.phase);
    try testing.expectEqual(@as(c.BOOL, 1), step.started_drag);

    // 4. Drag from overflow popover back onto menu bar -> AS_TRAY_DROP_BAR
    c.as_tray_drag_press(&st, c.AS_TRAY_DRAG_SRC_OVERFLOW, 4, L("h1.exe|u:0"), -1, 0, 0, c.POINT{ .x = 1005, .y = 55 }, 4000);
    c.as_tray_drag_move(&st, c.POINT{ .x = 1060, .y = 14 }, 4050, &geom, &step);
    try testing.expectEqual(@as(c.AsTrayDragPhase, c.AS_TRAY_DRAG_ACTIVE), st.phase);
    try testing.expectEqual(@as(c.AsTrayDropTarget, c.AS_TRAY_DROP_BAR), st.drop_target);
    try testing.expectEqual(@as(c_int, 1), st.bar_insert_idx);
    c.as_tray_drag_release(&st, &res);
    try testing.expectEqual(@as(c.BOOL, 1), res.committed);
    try testing.expectEqual(@as(c.AsTrayDropTarget, c.AS_TRAY_DROP_BAR), res.target);
    try testing.expectEqual(@as(c_int, 1), res.bar_insert_idx);
}

test "tray layout apply_drop reorders, hides, unhides, and preserves non-running entries" {
    var layout = [_]c.AsTrayLayoutItem{std.mem.zeroes(c.AsTrayLayoutItem)} ** 8;
    var count: c_int = 5;

    const keys = [_][:0]const u16{
        L("a.exe|u:1"),
        L("offline.exe|u:9"),
        L("b.exe|u:1"),
        L("h1.exe|u:0"),
        L("c.exe|u:1"),
    };
    for (keys, 0..) |k, i| {
        @memcpy(layout[i].key[0..k.len], k);
        layout[i].hidden = if (i == 3) 1 else 0;
    }

    // 1. Move c.exe before b.exe -> [a, offline, c, b, h1]
    try testing.expect(c.as_tray_layout_apply_drop(&layout, &count, 8, L("c.exe|u:1"), 0, L("b.exe|u:1"), null) != 0);
    try testing.expectEqualSlices(u16, L("a.exe|u:1"), std.mem.sliceTo(&layout[0].key, 0));
    try testing.expectEqualSlices(u16, L("offline.exe|u:9"), std.mem.sliceTo(&layout[1].key, 0));
    try testing.expectEqualSlices(u16, L("c.exe|u:1"), std.mem.sliceTo(&layout[2].key, 0));
    try testing.expectEqualSlices(u16, L("b.exe|u:1"), std.mem.sliceTo(&layout[3].key, 0));
    try testing.expectEqualSlices(u16, L("h1.exe|u:0"), std.mem.sliceTo(&layout[4].key, 0));

    // 2. Hide a.exe to overflow (append) -> [offline, c, b, h1, a(hidden)]
    try testing.expect(c.as_tray_layout_apply_drop(&layout, &count, 8, L("a.exe|u:1"), 1, null, null) != 0);
    try testing.expectEqualSlices(u16, L("a.exe|u:1"), std.mem.sliceTo(&layout[4].key, 0));
    try testing.expectEqual(@as(c.BOOL, 1), layout[4].hidden);

    // 3. Unhide h1.exe back onto bar after b.exe -> [offline, c, b, h1(visible), a(hidden)]
    try testing.expect(c.as_tray_layout_apply_drop(&layout, &count, 8, L("h1.exe|u:0"), 0, null, L("b.exe|u:1")) != 0);
    try testing.expectEqualSlices(u16, L("h1.exe|u:0"), std.mem.sliceTo(&layout[3].key, 0));
    try testing.expectEqual(@as(c.BOOL, 0), layout[3].hidden);

    // 4. Toggle hidden by key (case-insensitive)
    var new_hid: c.BOOL = 0;
    try testing.expect(c.as_tray_layout_toggle_hidden_by_key(&layout, count, L("C.EXE|U:1"), &new_hid) != 0);
    try testing.expectEqual(@as(c.BOOL, 1), new_hid);
    try testing.expectEqual(@as(c.BOOL, 1), layout[1].hidden);
}

// ---------------------------------------------------------------------------
// M3: attention service (app matching, blink detection, counts, clear rules)

fn attId(aumid: []const u16, exe: []const u16, pid: u32) c.AsAppIdentity {
    var id = std.mem.zeroes(c.AsAppIdentity);
    @memcpy(id.aumid[0..aumid.len], aumid);
    @memcpy(id.exe_path[0..exe.len], exe);
    id.pid = pid;
    return id;
}

fn attConfigureAll() void {
    c.as_attention_configure(c.AS_ATT_SRC_ALL, null, null, 0, null, 0);
}

test "attention match: AUMID, path, install root, aliases, pid, and app key" {
    attConfigureAll();
    const chrome_a = attId(L("Chrome"), L("C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe"), 0);
    const chrome_b = attId(L("chrome"), L("C:\\Other\\chrome.exe"), 0);
    const chrome_profile = attId(L("Chrome.ProfileX"), L("C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe"), 0);
    try testing.expect(c.as_attention_match(&chrome_a, &chrome_b) != 0); // same AUMID wins
    try testing.expect(c.as_attention_match(&chrome_a, &chrome_profile) == 0); // different AUMIDs stay apart

    const wx_main = attId(L(""), L("C:\\Program Files\\Tencent\\Weixin\\Weixin.exe"), 0);
    const wx_upper = attId(L(""), L("c:\\PROGRAM FILES\\tencent\\weixin\\WEIXIN.EXE"), 0);
    const wx_helper = attId(L(""), L("C:\\Program Files\\Tencent\\Weixin\\WeChatAppEx.exe"), 0);
    const wx_versioned = attId(L(""), L("C:\\Program Files\\Tencent\\Weixin\\4.1.0.13\\Weixin.exe"), 0);
    const qq = attId(L(""), L("C:\\Program Files\\Tencent\\QQ\\QQ.exe"), 0);
    try testing.expect(c.as_attention_match_strict(&wx_main, &wx_upper) != 0);
    try testing.expect(c.as_attention_match(&wx_main, &wx_helper) != 0); // same install root (tray helper)
    try testing.expect(c.as_attention_match_strict(&wx_main, &wx_helper) == 0);
    try testing.expect(c.as_attention_match(&wx_main, &wx_versioned) != 0);
    try testing.expect(c.as_attention_match(&wx_main, &qq) == 0); // same vendor, other product

    const discord_app = attId(L(""), L("C:\\Users\\u\\AppData\\Local\\Discord\\app-1.0.9\\Discord.exe"), 0);
    const discord_upd = attId(L(""), L("C:\\Users\\u\\AppData\\Local\\Discord\\Update.exe"), 0);
    try testing.expect(c.as_attention_match(&discord_app, &discord_upd) != 0);

    const notepad = attId(L(""), L("C:\\Windows\\System32\\notepad.exe"), 0);
    const cmd = attId(L(""), L("C:\\Windows\\System32\\cmd.exe"), 0);
    try testing.expect(c.as_attention_match(&notepad, &cmd) == 0); // system folders never share a root

    const tools_a = attId(L(""), L("D:\\Tools\\a.exe"), 0);
    const tools_b = attId(L(""), L("D:\\Tools\\Other\\b.exe"), 0);
    try testing.expect(c.as_attention_match(&tools_a, &tools_b) == 0); // unanchored roots must be equal

    var root: [520]u16 = undefined;
    try testing.expect(c.as_attention_app_root(L("C:\\Program Files\\Tencent\\Weixin\\4.1\\Weixin.exe"), &root, root.len) != 0);
    try testing.expectEqualSlices(u16, L("c:\\program files\\tencent\\weixin"), std.mem.sliceTo(&root, 0));

    // Aliases: helper exe -> main exe (strict matching too)
    var from = std.mem.zeroes([1][64]u16);
    var to = std.mem.zeroes([1][64]u16);
    @memcpy(from[0][0..L("weixinhelper.exe").len], L("weixinhelper.exe"));
    @memcpy(to[0][0..L("weixin.exe").len], L("weixin.exe"));
    c.as_attention_configure(c.AS_ATT_SRC_ALL, &from[0], &to[0], 1, null, 0);
    const helper_elsewhere = attId(L(""), L("D:\\Somewhere\\WeixinHelper.exe"), 0);
    try testing.expect(c.as_attention_match_strict(&helper_elsewhere, &wx_main) != 0);
    attConfigureAll();
    try testing.expect(c.as_attention_match_strict(&helper_elsewhere, &wx_main) == 0);

    const by_pid_a = attId(L(""), L(""), 4242);
    const by_pid_b = attId(L(""), L("C:\\x\\y.exe"), 4242);
    try testing.expect(c.as_attention_match(&by_pid_a, &by_pid_b) != 0);

    var key: [600]u16 = undefined;
    c.as_attention_make_app_key(&chrome_a, &key, key.len);
    try testing.expectEqualSlices(u16, L("aumid:chrome"), std.mem.sliceTo(&key, 0));
    c.as_attention_make_app_key(&wx_main, &key, key.len);
    try testing.expectEqualSlices(u16, L("exe:c:\\program files\\tencent\\weixin\\weixin.exe"), std.mem.sliceTo(&key, 0));
}

test "attention number extraction from titles and overlay descriptions" {
    try testing.expectEqual(@as(c_int, 3), c.as_attention_parse_title_count(L("(3) Inbox")));
    try testing.expectEqual(@as(c_int, 5), c.as_attention_parse_title_count(L("  (5) Test ")));
    try testing.expectEqual(@as(c_int, 3), c.as_attention_parse_title_count(L("微信(3)")));
    try testing.expectEqual(@as(c_int, 12), c.as_attention_parse_title_count(L("微信（12）")));
    try testing.expectEqual(@as(c_int, 7), c.as_attention_parse_title_count(L("[7] Chat")));
    try testing.expectEqual(@as(c_int, -1), c.as_attention_parse_title_count(L("Tool v2.3 (2026)")));
    try testing.expectEqual(@as(c_int, -1), c.as_attention_parse_title_count(L("Test")));
    try testing.expectEqual(@as(c_int, -1), c.as_attention_parse_title_count(L("(0) Inbox")));
    try testing.expectEqual(@as(c_int, -1), c.as_attention_parse_title_count(L("Report 2026")));
    try testing.expectEqual(@as(c_int, -1), c.as_attention_parse_title_count(L("Inbox (3) - Mail")));
    try testing.expectEqual(@as(c_int, -1), c.as_attention_parse_title_count(L("v2.3")));
    try testing.expectEqual(@as(c_int, -1), c.as_attention_parse_title_count(null));

    try testing.expectEqual(@as(c_int, 3), c.as_attention_parse_desc_count(L("3 unread messages")));
    try testing.expectEqual(@as(c_int, 3), c.as_attention_parse_desc_count(L("3 条未读")));
    try testing.expectEqual(@as(c_int, 120), c.as_attention_parse_desc_count(L("120 unread")));
    try testing.expectEqual(@as(c_int, 12), c.as_attention_parse_desc_count(L("You have 12 new")));
    try testing.expectEqual(@as(c_int, -1), c.as_attention_parse_desc_count(L("Unread")));
    try testing.expectEqual(@as(c_int, -1), c.as_attention_parse_desc_count(null));
}

test "tray blink detector: alternation, blank frames, steady frame, dynamic icons" {
    var b: c.AsTrayBlink = undefined;

    // Two non-blank frames every 500 ms: needs 4 changes within 2.5 s
    c.as_tray_blink_reset(&b);
    try testing.expect(c.as_tray_blink_feed(&b, 0xA, 0, 0) == 0);
    try testing.expect(c.as_tray_blink_feed(&b, 0xB, 0, 500) == 0);
    try testing.expect(c.as_tray_blink_feed(&b, 0xA, 0, 1000) == 0);
    try testing.expect(c.as_tray_blink_feed(&b, 0xB, 0, 1500) == 0);
    try testing.expect(c.as_tray_blink_feed(&b, 0xA, 0, 2000) != 0);
    try testing.expect(b.active != 0);
    try testing.expectEqual(@as(u32, 0xA), b.steady_hash);
    try testing.expect(c.as_tray_blink_tick(&b, 2400) == 0);
    try testing.expect(b.active != 0);
    try testing.expect(c.as_tray_blink_tick(&b, 3600) != 0); // quiet 1.5 s on the steady frame
    try testing.expect(b.active == 0);

    // Normal frame <-> blank frame (Weixin style): 3 changes are enough
    c.as_tray_blink_reset(&b);
    _ = c.as_tray_blink_feed(&b, 0x11, 0, 0);
    try testing.expect(c.as_tray_blink_feed(&b, 0, 1, 5000) == 0);
    try testing.expect(c.as_tray_blink_feed(&b, 0x11, 0, 5500) == 0);
    try testing.expect(c.as_tray_blink_feed(&b, 0, 1, 6000) != 0);
    try testing.expect(b.active != 0);
    try testing.expectEqual(@as(u32, 0x11), b.steady_hash);
    _ = c.as_tray_blink_feed(&b, 0x11, 0, 6500);
    try testing.expect(c.as_tray_blink_tick(&b, 7900) == 0);
    try testing.expect(c.as_tray_blink_tick(&b, 8000) != 0);
    try testing.expect(b.active == 0);
    try testing.expect(c.as_tray_blink_busy(&b, 9000) != 0);
    _ = c.as_tray_blink_tick(&b, 20000);
    try testing.expect(c.as_tray_blink_busy(&b, 20000) == 0);

    // Stopping on the blank frame still ends after the give-up timeout
    c.as_tray_blink_reset(&b);
    _ = c.as_tray_blink_feed(&b, 0x22, 0, 0);
    _ = c.as_tray_blink_feed(&b, 0, 1, 4000);
    _ = c.as_tray_blink_feed(&b, 0x22, 0, 4400);
    _ = c.as_tray_blink_feed(&b, 0, 1, 4800);
    try testing.expect(b.active != 0);
    try testing.expect(c.as_tray_blink_tick(&b, 6500) == 0);
    try testing.expect(c.as_tray_blink_tick(&b, 9800) != 0);

    // Single status change never counts
    c.as_tray_blink_reset(&b);
    _ = c.as_tray_blink_feed(&b, 0x33, 0, 0);
    try testing.expect(c.as_tray_blink_feed(&b, 0x34, 0, 1000) == 0);
    try testing.expect(b.active == 0);

    // memreduct-style: a new number every second, never repeats -> no attention
    c.as_tray_blink_reset(&b);
    var t: u64 = 0;
    var h: u32 = 100;
    while (t < 30000) : (t += 1000) {
        _ = c.as_tray_blink_feed(&b, h, 0, t);
        try testing.expect(b.active == 0);
        h += 1;
    }
    try testing.expect(b.dynamic != 0);

    // memreduct oscillating between two values once a second -> still not attention (too slow)
    c.as_tray_blink_reset(&b);
    t = 0;
    while (t < 20000) : (t += 1000) {
        _ = c.as_tray_blink_feed(&b, if ((t / 1000) % 2 == 0) 41 else 42, 0, t);
        try testing.expect(b.active == 0);
    }

    // Fast multi-frame animation (spinner) -> dynamic, never attention
    c.as_tray_blink_reset(&b);
    t = 0;
    while (t < 3000) : (t += 100) {
        _ = c.as_tray_blink_feed(&b, @as(u32, @intCast((t / 100) % 8)) + 500, 0, t);
        try testing.expect(b.active == 0);
    }
    try testing.expect(b.dynamic != 0);
}

test "attention service: tray + dock share state, activation and clear rules" {
    c.as_attention_reset();
    attConfigureAll();
    const hwnd = c.GetDesktopWindow();
    const wx_tray = attId(L(""), L("C:\\Program Files\\Tencent\\Weixin\\Weixin.exe"), 100);
    const wx_dock = attId(L(""), L("C:\\Program Files\\Tencent\\Weixin\\Weixin.exe"), 0);
    const wx_dock_versioned = attId(L(""), L("C:\\Program Files\\Tencent\\Weixin\\4.1\\Weixin.exe"), 0);
    var st: c.AsAttentionState = undefined;

    // 1. Tray blink -> attention for the pinned Dock identity (no window, no pid)
    const g0 = c.as_attention_generation();
    try testing.expect(c.as_attention_on_tray_icon(1, L("weixin.exe|u:1"), &wx_tray, 0x77, 0, 0) == 0);
    try testing.expect(c.as_attention_on_tray_icon(1, L("weixin.exe|u:1"), &wx_tray, 0, 1, 5000) == 0);
    try testing.expect(c.as_attention_on_tray_icon(1, L("weixin.exe|u:1"), &wx_tray, 0x77, 0, 5500) == 0);
    try testing.expect(c.as_attention_on_tray_icon(1, L("weixin.exe|u:1"), &wx_tray, 0, 1, 6000) != 0);
    try testing.expect(c.as_attention_generation() != g0);
    try testing.expect(c.as_attention_get_for_identity(&wx_dock, &st) != 0);
    try testing.expectEqual(@as(c_uint, c.AS_ATT_SRC_TRAY), st.sources);
    try testing.expectEqual(@as(c_int, -1), st.count);
    try testing.expectEqual(@as(u64, 6000), st.since_ms);
    try testing.expect(c.as_attention_get_for_identity(&wx_dock_versioned, &st) != 0);
    try testing.expect(c.as_attention_get_for_tray(1, &st) != 0);
    var steady: u32 = 0;
    try testing.expect(c.as_attention_tray_flashing(1, &steady) != 0);
    try testing.expectEqual(@as(u32, 0x77), steady);
    try testing.expect(c.as_attention_needs_tick(6000) != 0);

    // 2. Activation acknowledges the blinking tray (even while it keeps blinking)
    try testing.expect(c.as_attention_on_foreground(&wx_dock, 6200) != 0);
    try testing.expect(c.as_attention_get_for_identity(&wx_dock, &st) == 0);
    try testing.expect(st.tray_seen != 0);
    _ = c.as_attention_on_tray_icon(1, L("weixin.exe|u:1"), &wx_tray, 0x77, 0, 6500);
    try testing.expect(c.as_attention_get_for_identity(&wx_dock, &st) == 0);
    // Blink stops -> state resets; the next blink shows again
    const blink_gen = c.as_attention_generation();
    try testing.expect(c.as_attention_tick(8100) == 0);
    try testing.expect(c.as_attention_generation() != blink_gen);
    try testing.expect(c.as_attention_tray_flashing(1, null) == 0);
    _ = c.as_attention_on_tray_icon(1, L("weixin.exe|u:1"), &wx_tray, 0, 1, 20000);
    _ = c.as_attention_on_tray_icon(1, L("weixin.exe|u:1"), &wx_tray, 0x77, 0, 20400);
    try testing.expect(c.as_attention_on_tray_icon(1, L("weixin.exe|u:1"), &wx_tray, 0, 1, 20800) != 0);
    try testing.expect(c.as_attention_get_for_identity(&wx_dock, &st) != 0);

    // 3. Ignore list and source mask apply to both places
    var ignore = std.mem.zeroes([1][160]u16);
    @memcpy(ignore[0][0..L("WEIXIN.EXE|u:1").len], L("WEIXIN.EXE|u:1"));
    c.as_attention_configure(c.AS_ATT_SRC_ALL, null, null, 0, &ignore[0], 1);
    try testing.expect(c.as_attention_get_for_identity(&wx_dock, &st) == 0);
    c.as_attention_configure(c.AS_ATT_SRC_FLASH | c.AS_ATT_SRC_OVERLAY | c.AS_ATT_SRC_TITLE, null, null, 0, null, 0);
    try testing.expect(c.as_attention_get_for_identity(&wx_dock, &st) == 0);
    attConfigureAll();
    try testing.expect(c.as_attention_get_for_identity(&wx_dock, &st) != 0);

    // 4. Tray icon removed (app quit) clears it
    try testing.expect(c.as_attention_on_tray_removed(1) != 0);
    try testing.expect(c.as_attention_get_for_identity(&wx_dock, &st) == 0);

    // 5. FlashWindowEx: dot until the app is activated
    const app = attId(L(""), L("C:\\Apps\\Probe\\probe.exe"), 200);
    const app_dock = attId(L(""), L("C:\\Apps\\Probe\\probe.exe"), 0);
    const other = attId(L(""), L("C:\\Apps\\Other\\other.exe"), 300);
    try testing.expect(c.as_attention_on_flash(hwnd, &app, 1000) != 0);
    try testing.expect(c.as_attention_get_for_identity(&app_dock, &st) != 0);
    try testing.expectEqual(@as(c_uint, c.AS_ATT_SRC_FLASH), st.sources);
    try testing.expect(c.as_attention_on_foreground(&other, 1100) == 0);
    try testing.expect(c.as_attention_on_foreground(&app_dock, 1200) != 0);
    try testing.expect(c.as_attention_get_for_identity(&app_dock, &st) == 0);

    // 6. Overlay icon: number from the description, activation does NOT clear it
    try testing.expect(c.as_attention_on_overlay(hwnd, &app, 1, 2000) != 0);
    try testing.expect(c.as_attention_get_for_identity(&app_dock, &st) != 0);
    try testing.expectEqual(@as(c_int, -1), st.count);
    try testing.expect(c.as_attention_on_overlay_desc(hwnd, &app, L("3 unread"), 2001) != 0);
    _ = c.as_attention_get_for_identity(&app_dock, &st);
    try testing.expectEqual(@as(c_int, 3), st.count);
    try testing.expect(c.as_attention_on_overlay_desc(hwnd, &app, L("12 unread"), 2100) != 0);
    _ = c.as_attention_get_for_identity(&app_dock, &st);
    try testing.expectEqual(@as(c_int, 12), st.count);
    try testing.expect(c.as_attention_on_foreground(&app_dock, 2200) == 0);
    _ = c.as_attention_get_for_identity(&app_dock, &st);
    try testing.expectEqual(@as(c_int, 12), st.count);
    try testing.expect(c.as_attention_on_overlay(hwnd, &app, 0, 2300) != 0);
    try testing.expect(c.as_attention_get_for_identity(&app_dock, &st) == 0);
    // Description before the icon: number is kept, nothing shows until the icon arrives
    try testing.expect(c.as_attention_on_overlay_desc(hwnd, &app, L("5 unread"), 2400) == 0);
    try testing.expect(c.as_attention_get_for_identity(&app_dock, &st) == 0);
    try testing.expect(c.as_attention_on_overlay(hwnd, &app, 1, 2401) != 0);
    _ = c.as_attention_get_for_identity(&app_dock, &st);
    try testing.expectEqual(@as(c_int, 5), st.count);

    // 7. Title number merges by maximum (not sum); title back to plain clears it
    try testing.expect(c.as_attention_on_title(hwnd, &app, L("(7) Probe"), 3000) != 0);
    _ = c.as_attention_get_for_identity(&app_dock, &st);
    try testing.expectEqual(@as(c_int, 7), st.count);
    try testing.expectEqual(@as(c_uint, c.AS_ATT_SRC_OVERLAY | c.AS_ATT_SRC_TITLE), st.sources);
    try testing.expect(c.as_attention_on_title(hwnd, &app, L("Probe"), 3100) != 0);
    _ = c.as_attention_get_for_identity(&app_dock, &st);
    try testing.expectEqual(@as(c_int, 5), st.count);
    try testing.expect(c.as_attention_on_title(hwnd, &app, L("Tool v2.3 (2026)"), 3200) == 0);

    // 8. Window destroyed clears every window-sourced signal
    _ = c.as_attention_on_flash(hwnd, &app, 4000);
    try testing.expect(c.as_attention_snapshot(null, 0) == 2);
    try testing.expect(c.as_attention_on_window_destroyed(hwnd) != 0);
    try testing.expect(c.as_attention_get_for_identity(&app_dock, &st) == 0);
    try testing.expect(c.as_attention_snapshot(null, 0) == 0);
    c.as_attention_reset();
}

test "Dock Jump List configuration defaults and round trips" {
    const cfg = try testing.allocator.create(c.AsConfig);
    defer testing.allocator.destroy(cfg);
    const empty = "{}";
    try testing.expect(c.as_config_parse_json(empty.ptr, empty.len, cfg) != 0);
    try testing.expect(cfg.dock.jump_lists != 0);
    try testing.expectEqual(@as(c_uint, c.AS_JUMP_LIST_AUTO), cfg.dock.jump_list_method);
    try testing.expectEqual(@as(c_int, 10), cfg.dock.jump_list_max_per_category);
    const custom = "{\"dock\":{\"jumpLists\":false,\"jumpListMethod\":\"files\",\"jumpListMaxPerCategory\":4}}";
    try testing.expect(c.as_config_parse_json(custom.ptr, custom.len, cfg) != 0);
    const out = try testing.allocator.alloc(u8, c.as_config_serialize_json(cfg, null, 0) + 1);
    defer testing.allocator.free(out);
    const written = c.as_config_serialize_json(cfg, out.ptr, out.len);
    try testing.expect(c.as_config_parse_json(out.ptr, written, cfg) != 0);
    try testing.expect(cfg.dock.jump_lists == 0);
    try testing.expectEqual(@as(c_uint, c.AS_JUMP_LIST_FILES), cfg.dock.jump_list_method);
    try testing.expectEqual(@as(c_int, 4), cfg.dock.jump_list_max_per_category);
}

test "config JSON round-trip preserves badge sources, title apps, aliases, and tray attention ignore" {
    const alloc = testing.allocator;
    const cfg = try alloc.create(c.AsConfig);
    defer alloc.destroy(cfg);
    const reparsed = try alloc.create(c.AsConfig);
    defer alloc.destroy(reparsed);

    // Defaults when absent
    const empty = "{ \"schemaVersion\": 1 }";
    try testing.expect(c.as_config_parse_json(empty.ptr, empty.len, cfg) != 0);
    try testing.expect(cfg.dock.badges != 0);
    try testing.expectEqual(@as(c_uint, c.AS_BADGE_AUTO), cfg.dock.badge_style);
    try testing.expectEqual(@as(c_uint, c.AS_BADGE_BOUNCE_ONCE), cfg.dock.badge_bounce);
    try testing.expectEqual(@as(c_uint, c.AS_TRAY_ATTENTION_DOT), cfg.menu_bar.tray_attention_style);
    try testing.expect(cfg.dock.badge_source_tray != 0 and cfg.dock.badge_source_flash != 0);
    try testing.expect(cfg.dock.badge_source_overlay != 0 and cfg.dock.badge_source_title != 0);
    try testing.expectEqual(@as(c_int, 5), cfg.dock.badge_title_app_count);
    try testing.expectEqualSlices(u16, L("msedge.exe"), std.mem.sliceTo(&cfg.dock.badge_title_apps[0], 0));
    try testing.expectEqual(@as(c_int, 0), cfg.dock.badge_alias_count);
    try testing.expectEqual(@as(c_int, 0), cfg.menu_bar.tray_attention_ignore_count);

    const sample =
        \\{
        \\  "schemaVersion": 1,
        \\  "dock": {
        \\    "badges": false, "badgeStyle": "dotOnly", "badgeBounce": "untilActive",
        \\    "badgeSources": { "tray": true, "flash": false, "overlay": true, "title": false },
        \\    "badgeTitleApps": ["chrome.exe", "thunderbird.exe"],
        \\    "badgeAliases": { "weixinhelper.exe": "weixin.exe", "qqhelper.exe": "qq.exe" }
        \\  },
        \\  "menuBar": { "trayAttentionStyle": "both", "trayAttentionIgnore": ["memreduct.exe|u:100"] }
        \\}
    ;
    try testing.expect(c.as_config_parse_json(sample.ptr, sample.len, cfg) != 0);
    try testing.expect(cfg.dock.badge_source_flash == 0 and cfg.dock.badge_source_title == 0);
    try testing.expect(cfg.dock.badge_source_tray != 0 and cfg.dock.badge_source_overlay != 0);
    try testing.expectEqual(@as(c_int, 2), cfg.dock.badge_title_app_count);
    try testing.expectEqual(@as(c_int, 2), cfg.dock.badge_alias_count);
    try testing.expectEqualSlices(u16, L("weixinhelper.exe"), std.mem.sliceTo(&cfg.dock.badge_alias_from[0], 0));
    try testing.expectEqualSlices(u16, L("weixin.exe"), std.mem.sliceTo(&cfg.dock.badge_alias_to[0], 0));
    try testing.expectEqual(@as(c_int, 1), cfg.menu_bar.tray_attention_ignore_count);

    const needed = c.as_config_serialize_json(cfg, null, 0);
    const out = try alloc.alloc(u8, needed + 16);
    defer alloc.free(out);
    const written = c.as_config_serialize_json(cfg, out.ptr, out.len);
    try testing.expect(written > 0);
    try testing.expect(c.as_config_parse_json(out.ptr, written, reparsed) != 0);
    try testing.expect(reparsed.dock.badges == 0);
    try testing.expectEqual(@as(c_uint, c.AS_BADGE_DOT_ONLY), reparsed.dock.badge_style);
    try testing.expectEqual(@as(c_uint, c.AS_BADGE_BOUNCE_UNTIL_ACTIVE), reparsed.dock.badge_bounce);
    try testing.expectEqual(@as(c_uint, c.AS_TRAY_ATTENTION_BOTH), reparsed.menu_bar.tray_attention_style);
    try testing.expect(reparsed.dock.badge_source_flash == 0 and reparsed.dock.badge_source_title == 0);
    try testing.expect(reparsed.dock.badge_source_tray != 0 and reparsed.dock.badge_source_overlay != 0);
    try testing.expectEqual(@as(c_int, 2), reparsed.dock.badge_title_app_count);
    try testing.expectEqualSlices(u16, L("thunderbird.exe"), std.mem.sliceTo(&reparsed.dock.badge_title_apps[1], 0));
    try testing.expectEqual(@as(c_int, 2), reparsed.dock.badge_alias_count);
    try testing.expectEqualSlices(u16, L("qqhelper.exe"), std.mem.sliceTo(&reparsed.dock.badge_alias_from[1], 0));
    try testing.expectEqualSlices(u16, L("qq.exe"), std.mem.sliceTo(&reparsed.dock.badge_alias_to[1], 0));
    try testing.expectEqual(@as(c_int, 1), reparsed.menu_bar.tray_attention_ignore_count);
    try testing.expectEqualSlices(u16, L("memreduct.exe|u:100"), std.mem.sliceTo(&reparsed.menu_bar.tray_attention_ignore[0], 0));

    // Explicitly empty lists stay empty after a round trip
    const cleared = "{ \"dock\": { \"badgeTitleApps\": [], \"badgeAliases\": {} } }";
    try testing.expect(c.as_config_parse_json(cleared.ptr, cleared.len, cfg) != 0);
    try testing.expectEqual(@as(c_int, 0), cfg.dock.badge_title_app_count);
    const w2 = c.as_config_serialize_json(cfg, out.ptr, out.len);
    try testing.expect(c.as_config_parse_json(out.ptr, w2, reparsed) != 0);
    try testing.expectEqual(@as(c_int, 0), reparsed.dock.badge_title_app_count);
    try testing.expectEqual(@as(c_int, 0), reparsed.dock.badge_alias_count);
}

fn surfaceDefaults(for_dock: bool) c.AsSurfaceStyle {
    var s: c.AsSurfaceStyle = undefined;
    c.as_surface_style_defaults(&s, if (for_dock) 1 else 0);
    return s;
}

fn surfaceEnv(dark: bool) c.AsSurfaceEnv {
    var e: c.AsSurfaceEnv = undefined;
    c.as_surface_env_defaults(&e, if (dark) 1 else 0);
    return e;
}

fn surfaceResolve(s: c.AsSurfaceStyle, e: c.AsSurfaceEnv, for_dock: bool) c.AsSurfaceResolved {
    var r: c.AsSurfaceResolved = undefined;
    c.as_surface_resolve(&s, &e, if (for_dock) 1 else 0, 96, &r);
    return r;
}

fn expectColor(col: c.AsColor, r: u8, g: u8, b: u8, a: u8) !void {
    try testing.expectEqual(r, col.r);
    try testing.expectEqual(g, col.g);
    try testing.expectEqual(b, col.b);
    try testing.expectEqual(a, col.a);
}

test "surface style defaults reproduce the pre-appearance menu bar and Dock colours" {
    const mb = surfaceDefaults(false);
    try testing.expectEqual(@as(c_uint, c.AS_MAT_ACRYLIC), mb.material);
    try testing.expectEqual(@as(c_int, 75), mb.opacity);
    try testing.expectEqual(@as(c_int, 0), mb.corner_radius);
    const dock = surfaceDefaults(true);
    try testing.expectEqual(@as(c_uint, c.AS_MAT_TRANSLUCENT), dock.material);
    try testing.expectEqual(@as(c_int, 20), dock.corner_radius);

    const mb_dark = surfaceResolve(mb, surfaceEnv(true), false);
    try testing.expectEqual(@as(c_uint, c.AS_MAT_ACRYLIC), mb_dark.effective);
    try testing.expectEqual(@as(c_int, 4), mb_dark.accent_state);
    try expectColor(mb_dark.accent_gradient, 29, 29, 31, 186);
    try testing.expectEqual(@as(u8, 0), mb_dark.fill.a);
    try expectColor(mb_dark.text, 238, 238, 240, 255);
    try expectColor(mb_dark.border, 255, 255, 255, 34);
    try testing.expectEqual(@as(u8, 0), mb_dark.text_shadow.a);
    try testing.expect(mb_dark.fallback_reason == null);

    const mb_light = surfaceResolve(mb, surfaceEnv(false), false);
    try expectColor(mb_light.accent_gradient, 245, 245, 247, 198);
    try expectColor(mb_light.text, 20, 20, 22, 255);
    try expectColor(mb_light.border, 0, 0, 0, 28);

    const dock_dark = surfaceResolve(dock, surfaceEnv(true), true);
    try testing.expectEqual(@as(c_int, 0), dock_dark.accent_state);
    try expectColor(dock_dark.fill, 30, 30, 30, 192);
    try expectColor(dock_dark.border, 255, 255, 255, 56);
    try testing.expectEqual(@as(f32, 20.0), dock_dark.corner_px);
    const dock_light = surfaceResolve(dock, surfaceEnv(false), true);
    try expectColor(dock_light.fill, 245, 245, 247, 199);

    var r144: c.AsSurfaceResolved = undefined;
    const env_dark = surfaceEnv(true);
    c.as_surface_resolve(&dock, &env_dark, 1, 144, &r144);
    try testing.expectEqual(@as(f32, 30.0), r144.corner_px);
}

test "surface style normalize clamps every field" {
    var s = surfaceDefaults(true);
    s.material = 99;
    s.tint_mode = 7;
    s.foreground = 9;
    s.opacity = 150;
    s.corner_radius = 40;
    s.border = 7;
    s.border_opacity = -3;
    s.shadow = 101;
    s.highlight = -1;
    s.edge_thickness = 300;
    s.noise = 250;
    s.blur_strength = -9;
    s.tint_custom.a = 12;
    c.as_surface_style_normalize(&s);
    try testing.expectEqual(@as(c_uint, c.AS_MAT_TRANSLUCENT), s.material);
    try testing.expectEqual(@as(c_uint, c.AS_TINT_AUTO), s.tint_mode);
    try testing.expectEqual(@as(c_uint, c.AS_FG_AUTO), s.foreground);
    try testing.expectEqual(@as(c_int, 100), s.opacity);
    try testing.expectEqual(@as(c_int, 32), s.corner_radius);
    try testing.expectEqual(@as(c_int, 1), s.border);
    try testing.expectEqual(@as(c_int, 0), s.border_opacity);
    try testing.expectEqual(@as(c_int, 100), s.shadow);
    try testing.expectEqual(@as(c_int, 0), s.highlight);
    try testing.expectEqual(@as(c_int, 100), s.edge_thickness);
    try testing.expectEqual(@as(c_int, 100), s.noise);
    try testing.expectEqual(@as(c_int, 0), s.blur_strength);
    try testing.expectEqual(@as(u8, 255), s.tint_custom.a);
}

test "surface resolve follows the fallback table for transparency, high contrast, battery saver and composition" {
    var acrylic = surfaceDefaults(false);
    acrylic.opacity = 40;

    var env = surfaceEnv(true);
    env.transparency_enabled = 0;
    const no_tr = surfaceResolve(acrylic, env, false);
    try testing.expectEqual(@as(c_uint, c.AS_MAT_SOLID), no_tr.effective);
    try testing.expectEqual(@as(c_int, 0), no_tr.accent_state);
    try testing.expectEqual(@as(u8, 255), no_tr.fill.a);
    try testing.expect(no_tr.fallback_reason != null);
    var clear = surfaceDefaults(false);
    clear.material = c.AS_MAT_CLEAR;
    try testing.expectEqual(@as(c_uint, c.AS_MAT_SOLID), surfaceResolve(clear, env, false).effective);

    env = surfaceEnv(true);
    env.high_contrast = 1;
    env.high_contrast_bg = c.as_rgba(0, 0, 0, 255);
    env.high_contrast_text = c.as_rgba(255, 255, 0, 255);
    const hc = surfaceResolve(acrylic, env, false);
    try testing.expectEqual(@as(c_uint, c.AS_MAT_SOLID), hc.effective);
    try expectColor(hc.fill, 0, 0, 0, 255);
    try expectColor(hc.text, 255, 255, 0, 255);
    try testing.expect(hc.fallback_reason != null);

    env = surfaceEnv(true);
    env.battery_saver = 1;
    const normal = surfaceResolve(acrylic, surfaceEnv(true), false);
    const saver = surfaceResolve(acrylic, env, false);
    try testing.expectEqual(@as(c_uint, c.AS_MAT_TRANSLUCENT), saver.effective);
    try testing.expectEqual(@as(c_int, 0), saver.accent_state);
    try testing.expectEqual(normal.accent_gradient.a, saver.fill.a);
    var liquid = surfaceDefaults(true);
    liquid.material = c.AS_MAT_LIQUID_GLASS;
    try testing.expectEqual(@as(c_uint, c.AS_MAT_TRANSLUCENT), surfaceResolve(liquid, env, true).effective);
    var solid = surfaceDefaults(true);
    solid.material = c.AS_MAT_SOLID;
    const solid_saver = surfaceResolve(solid, env, true);
    try testing.expectEqual(@as(c_uint, c.AS_MAT_SOLID), solid_saver.effective);
    try testing.expect(solid_saver.fallback_reason == null);

    env = surfaceEnv(true);
    env.composition_failed = 1;
    const failed = surfaceResolve(acrylic, env, false);
    try testing.expectEqual(@as(c_uint, c.AS_MAT_TRANSLUCENT), failed.effective);
    try testing.expect(failed.fill.a >= 217);
    try testing.expect(failed.fallback_reason != null);

    const clear_dark = surfaceResolve(clear, surfaceEnv(true), false);
    try testing.expect(clear_dark.text_is_light != 0);
    try testing.expect(clear_dark.text_shadow.a > 0);
    try testing.expectEqual(@as(c_int, 0), clear_dark.accent_state);
    try testing.expectEqual(@as(u8, 0), clear_dark.fill.a);
    try testing.expectEqual(@as(u8, 0), clear_dark.border.a);
    const clear_light = surfaceResolve(clear, surfaceEnv(false), false);
    try testing.expect(clear_light.text_is_light == 0);
}

test "surface foreground auto-picks contrast from backdrop luminance and ignores blur strength under plan A" {
    try testing.expect(@abs(c.as_color_contrast_ratio(c.as_rgba(0, 0, 0, 255), c.as_rgba(255, 255, 255, 255)) - 21.0) < 0.01);

    var clear = surfaceDefaults(false);
    clear.material = c.AS_MAT_CLEAR;
    var bright = surfaceEnv(true);
    bright.backdrop_luma = 0.95;
    try testing.expect(surfaceResolve(clear, bright, false).text_is_light == 0);
    var dark_wall = surfaceEnv(false);
    dark_wall.backdrop_luma = 0.02;
    try testing.expect(surfaceResolve(clear, dark_wall, false).text_is_light != 0);

    var forced = clear;
    forced.foreground = c.AS_FG_LIGHT;
    const forced_r = surfaceResolve(forced, bright, false);
    try testing.expect(forced_r.text_is_light != 0);
    try testing.expect(forced_r.low_contrast != 0);
    try testing.expect(forced_r.text_shadow.a > 0);

    var a = surfaceDefaults(true);
    a.material = c.AS_MAT_BLUR;
    var b = a;
    a.blur_strength = 0;
    b.blur_strength = 100;
    const ra = surfaceResolve(a, surfaceEnv(true), true);
    const rb = surfaceResolve(b, surfaceEnv(true), true);
    try testing.expect(std.mem.eql(u8, std.mem.asBytes(&ra), std.mem.asBytes(&rb)));
    try testing.expectEqual(@as(c_int, 3), ra.accent_state);
}

test "surface tint strings and wallpaper region mapping" {
    var mode: c.AsTintMode = undefined;
    var color = c.as_rgba(0, 0, 0, 0);
    try testing.expect(c.as_surface_parse_tint("#1a2B3c", &mode, &color) != 0);
    try testing.expectEqual(@as(c_uint, c.AS_TINT_CUSTOM), mode);
    try expectColor(color, 0x1A, 0x2B, 0x3C, 255);
    var buf: [16]u8 = undefined;
    c.as_surface_format_tint(mode, color, &buf, buf.len);
    try testing.expectEqualStrings("#1A2B3C", std.mem.sliceTo(&buf, 0));
    try testing.expect(c.as_surface_parse_tint("Accent", &mode, &color) != 0);
    try testing.expectEqual(@as(c_uint, c.AS_TINT_ACCENT), mode);
    try testing.expect(c.as_surface_parse_tint("#12345", &mode, &color) == 0);
    try testing.expectEqual(@as(c_uint, c.AS_TINT_AUTO), mode);
    try testing.expectEqual(@as(c_uint, c.AS_MAT_LIQUID_GLASS), c.as_surface_material_from_name("liquidglass", c.AS_MAT_SOLID));
    try testing.expectEqual(@as(c_uint, c.AS_MAT_SOLID), c.as_surface_material_from_name("bogus", c.AS_MAT_SOLID));

    const bar = c.RECT{ .left = 0, .top = 0, .right = 2560, .bottom = 35 };
    var rc: c.RECT = undefined;
    // fill, same aspect: top 35 px of 1440 -> top 4 rows of a 256x144 thumbnail
    try testing.expect(c.as_surface_wallpaper_region(4, 2560, 1440, 256, 144, bar, &rc) != 0);
    try testing.expect(rc.left == 0 and rc.top == 0 and rc.right == 256 and rc.bottom == 4);
    // fill, square image: cropped vertically, bar maps to rows 56..60
    try testing.expect(c.as_surface_wallpaper_region(4, 2560, 1440, 256, 256, bar, &rc) != 0);
    try testing.expect(rc.top == 56 and rc.bottom == 60 and rc.right == 256);
    // stretch, square image
    try testing.expect(c.as_surface_wallpaper_region(2, 2560, 1440, 256, 256, bar, &rc) != 0);
    try testing.expect(rc.top == 0 and rc.bottom == 7);
    // fit, wide image letterboxed: the bar lies on the background colour
    try testing.expect(c.as_surface_wallpaper_region(3, 2560, 1440, 256, 64, bar, &rc) == 0);
}

test "config appearance parses, clamps, and round-trips" {
    const alloc = testing.allocator;
    const cfg = try alloc.create(c.AsConfig);
    defer alloc.destroy(cfg);
    const reparsed = try alloc.create(c.AsConfig);
    defer alloc.destroy(reparsed);

    const empty = "{ \"schemaVersion\": 1 }";
    try testing.expect(c.as_config_parse_json(empty.ptr, empty.len, cfg) != 0);
    try testing.expect(cfg.appearance.linked != 0);
    try testing.expectEqual(@as(c_uint, c.AS_MAT_ACRYLIC), cfg.appearance.menu_bar.material);
    try testing.expectEqual(@as(c_uint, c.AS_MAT_TRANSLUCENT), cfg.appearance.dock.material);
    try testing.expectEqualStrings("system", std.mem.sliceTo(&cfg.appearance.accent_color, 0));
    try testing.expectEqual(@as(c_int, 0), cfg.appearance.user_preset_count);

    const sample =
        \\{
        \\  "appearance": {
        \\    "linked": false,
        \\    "menuBar": { "material": "clear", "tint": "#102030", "opacity": 150, "foreground": "dark", "noise": 33 },
        \\    "dock": { "material": "liquidGlass", "tint": "accent", "opacity": 18, "highlight": 70,
        \\              "edgeThickness": 60, "cursorHighlight": true, "cornerRadius": 99, "futureKnob": 1 },
        \\    "preset": "liquid-glass",
        \\    "userPresets": [
        \\      { "id": "u-1", "name": "我的蓝色", "menuBar": { "material": "bogus", "tint": "nope" },
        \\        "dockSize": { "iconSize": 200, "magnificationMaxScale": 9, "padding": "Roomy" },
        \\        "menuBarSize": { "height": 10 } },
        \\      { "name": "x" }
        \\    ],
        \\    "accentColor": "#ZZZ"
        \\  }
        \\}
    ;
    try testing.expect(c.as_config_parse_json(sample.ptr, sample.len, cfg) != 0);
    const a = &cfg.appearance;
    try testing.expect(a.linked == 0);
    try testing.expectEqual(@as(c_uint, c.AS_MAT_CLEAR), a.menu_bar.material);
    try testing.expectEqual(@as(c_uint, c.AS_TINT_CUSTOM), a.menu_bar.tint_mode);
    try expectColor(a.menu_bar.tint_custom, 0x10, 0x20, 0x30, 255);
    try testing.expectEqual(@as(c_int, 100), a.menu_bar.opacity);
    try testing.expectEqual(@as(c_uint, c.AS_FG_DARK), a.menu_bar.foreground);
    try testing.expectEqual(@as(c_int, 33), a.menu_bar.noise);
    try testing.expectEqual(@as(c_uint, c.AS_MAT_LIQUID_GLASS), a.dock.material);
    try testing.expectEqual(@as(c_uint, c.AS_TINT_ACCENT), a.dock.tint_mode);
    try testing.expectEqual(@as(c_int, 18), a.dock.opacity);
    try testing.expectEqual(@as(c_int, 70), a.dock.highlight);
    try testing.expectEqual(@as(c_int, 60), a.dock.edge_thickness);
    try testing.expect(a.dock.cursor_highlight != 0);
    try testing.expectEqual(@as(c_int, 32), a.dock.corner_radius);
    try testing.expectEqualStrings("liquid-glass", std.mem.sliceTo(&a.preset, 0));
    try testing.expectEqualStrings("system", std.mem.sliceTo(&a.accent_color, 0));
    try testing.expectEqual(@as(c_int, 2), a.user_preset_count);
    const p0 = &a.user_presets[0];
    try testing.expectEqualSlices(u16, L("我的蓝色"), std.mem.sliceTo(&p0.name, 0));
    try testing.expectEqual(@as(c_uint, c.AS_MAT_ACRYLIC), p0.menu_bar.material);
    try testing.expectEqual(@as(c_uint, c.AS_TINT_AUTO), p0.menu_bar.tint_mode);
    try testing.expectEqual(@as(c_int, 96), p0.dock_icon_size);
    try testing.expectEqual(@as(f64, 2.5), p0.dock_magnification_max_scale);
    try testing.expectEqualStrings("roomy", std.mem.sliceTo(&p0.dock_padding, 0));
    try testing.expectEqual(@as(c_int, 24), p0.menu_bar_height);
    try testing.expectEqualStrings("u-2", std.mem.sliceTo(&a.user_presets[1].id, 0));
    try testing.expectEqual(@as(c_int, 48), a.user_presets[1].dock_icon_size);

    const needed = c.as_config_serialize_json(cfg, null, 0);
    const out = try alloc.alloc(u8, needed + 16);
    defer alloc.free(out);
    const written = c.as_config_serialize_json(cfg, out.ptr, out.len);
    try testing.expect(c.as_config_parse_json(out.ptr, written, reparsed) != 0);
    const out2 = try alloc.alloc(u8, needed + 16);
    defer alloc.free(out2);
    const written2 = c.as_config_serialize_json(reparsed, out2.ptr, out2.len);
    try testing.expectEqualStrings(out[0..written], out2[0..written2]);
    try testing.expect(std.mem.indexOf(u8, out[0..written], "\"appearance\"") != null);
    try testing.expect(std.mem.indexOf(u8, out[0..written], "\"extra") == null);
    try testing.expect(c.as_surface_style_equal(&cfg.appearance.dock, &reparsed.appearance.dock) != 0);
}

test "A3 dock size ranges normalize to 32..96 even and 1.0..2.5" {
    try testing.expectEqual(@as(c_int, 34), c.as_dock_icon_size_normalize(33));
    try testing.expectEqual(@as(c_int, 32), c.as_dock_icon_size_normalize(20));
    try testing.expectEqual(@as(c_int, 96), c.as_dock_icon_size_normalize(120));
    try testing.expectEqual(@as(c_int, 48), c.as_dock_icon_size_normalize(48));
    try testing.expectEqual(@as(f64, 1.8), c.as_dock_mag_scale_normalize(std.math.nan(f64)));
    try testing.expectEqual(@as(f64, 1.0), c.as_dock_mag_scale_normalize(0.5));
    try testing.expectEqual(@as(f64, 2.5), c.as_dock_mag_scale_normalize(3.0));
    try testing.expectEqual(@as(f64, 2.2), c.as_dock_mag_scale_normalize(2.2));
}

test "A3 dock metrics: standard padding reproduces the legacy layout" {
    var m: c.AsDockMetrics = undefined;
    c.as_dock_metrics(48, c.AS_DOCK_PADDING_STANDARD, 1.8, &m);
    try testing.expectEqual(@as(c_int, 8), m.inset);
    try testing.expectEqual(@as(c_int, 68), m.plate_h);
    try testing.expectEqual(@as(c_int, 12), m.icon_floor);
    try testing.expectEqual(@as(c_int, 4), m.bottom_gap);
    try testing.expectEqual(@as(c_int, 72), m.reserve);
    try testing.expectEqual(@as(c_int, 168), m.window_h);
    c.as_dock_metrics(64, c.AS_DOCK_PADDING_STANDARD, 1.8, &m);
    try testing.expectEqual(@as(c_int, 84), m.plate_h);
    try testing.expectEqual(@as(c_int, 88), m.reserve);
    try testing.expectEqual(@as(c_int, 216), m.window_h);
    // 4 + 12 + ceil(64 * 2.6) + 40 outgrows the legacy 216
    c.as_dock_metrics(64, c.AS_DOCK_PADDING_STANDARD, 2.2, &m);
    try testing.expectEqual(@as(c_int, 223), m.window_h);
    c.as_dock_metrics(36, c.AS_DOCK_PADDING_STANDARD, 1.8, &m);
    try testing.expectEqual(@as(c_int, 60), m.reserve);
}

test "A3 dock metrics: compact, roomy and 96 px at 2.5x" {
    var m: c.AsDockMetrics = undefined;
    c.as_dock_metrics(32, c.AS_DOCK_PADDING_COMPACT, 1.0, &m);
    try testing.expectEqual(@as(c_int, 6), m.pad);
    try testing.expectEqual(@as(c_int, 4), m.inset);
    try testing.expectEqual(@as(c_int, 44), m.plate_h);
    try testing.expectEqual(@as(c_int, 8), m.icon_floor);
    try testing.expectEqual(@as(c_int, 48), m.reserve);
    try testing.expectEqual(@as(c_int, 168), m.window_h);
    c.as_dock_metrics(96, c.AS_DOCK_PADDING_ROOMY, 2.5, &m);
    try testing.expectEqual(@as(c_int, 14), m.pad);
    try testing.expectEqual(@as(c_int, 124), m.plate_h);
    try testing.expectEqual(@as(c_int, 128), m.reserve);
    // 4 gap + 16 floor + ceil(96 * 2.9) + 40 tooltip
    try testing.expectEqual(@as(c_int, 339), m.window_h);
    c.as_dock_metrics(200, @as(c.AsDockPadding, 9), 99.0, &m);
    try testing.expectEqual(@as(c_int, 10), m.pad);
    try testing.expectEqual(@as(c_int, 116), m.plate_h);
}

test "A3 dock padding names parse case-insensitively and round-trip through config" {
    try testing.expectEqual(@as(c_uint, c.AS_DOCK_PADDING_ROOMY), c.as_dock_padding_from_name("Roomy"));
    try testing.expectEqual(@as(c_uint, c.AS_DOCK_PADDING_COMPACT), c.as_dock_padding_from_name("compact"));
    try testing.expectEqual(@as(c_uint, c.AS_DOCK_PADDING_STANDARD), c.as_dock_padding_from_name("huge"));
    try testing.expectEqual(@as(c_uint, c.AS_DOCK_PADDING_STANDARD), c.as_dock_padding_from_name(null));
    try testing.expectEqualStrings("roomy", std.mem.sliceTo(c.as_dock_padding_name(c.AS_DOCK_PADDING_ROOMY), 0));

    const alloc = testing.allocator;
    const cfg = try alloc.create(c.AsConfig);
    defer alloc.destroy(cfg);
    const reparsed = try alloc.create(c.AsConfig);
    defer alloc.destroy(reparsed);
    c.as_config_init_defaults(cfg);
    try testing.expectEqual(@as(c_uint, c.AS_DOCK_PADDING_STANDARD), cfg.dock.padding);

    const sample =
        \\{ "dock": { "iconSize": 33, "magnificationMaxScale": 1.0, "padding": "ROOMY" } }
    ;
    try testing.expect(c.as_config_parse_json(sample.ptr, sample.len, cfg) != 0);
    try testing.expectEqual(@as(c_int, 34), cfg.dock.icon_size);
    try testing.expectEqual(@as(f64, 1.0), cfg.dock.magnification_max_scale);
    try testing.expectEqual(@as(c_uint, c.AS_DOCK_PADDING_ROOMY), cfg.dock.padding);

    const needed = c.as_config_serialize_json(cfg, null, 0);
    const out = try alloc.alloc(u8, needed + 16);
    defer alloc.free(out);
    const written = c.as_config_serialize_json(cfg, out.ptr, out.len);
    try testing.expect(std.mem.indexOf(u8, out[0..written], "\"padding\": \"roomy\"") != null);
    try testing.expect(c.as_config_parse_json(out.ptr, written, reparsed) != 0);
    try testing.expectEqual(@as(c_uint, c.AS_DOCK_PADDING_ROOMY), reparsed.dock.padding);
    try testing.expectEqual(@as(c_int, 34), reparsed.dock.icon_size);

    const bogus =
        \\{ "dock": { "padding": "huge" } }
    ;
    try testing.expect(c.as_config_parse_json(bogus.ptr, bogus.len, reparsed) != 0);
    try testing.expectEqual(@as(c_uint, c.AS_DOCK_PADDING_STANDARD), reparsed.dock.padding);
}

test "A4 slider math snaps to step, clamps and strips float noise" {
    try testing.expectEqual(@as(f64, 48), c.as_sp_slider_snap(47.2, 32, 96, 2));
    try testing.expectEqual(@as(f64, 32), c.as_sp_slider_snap(-5, 32, 96, 2));
    try testing.expectEqual(@as(f64, 96), c.as_sp_slider_snap(1000, 32, 96, 2));
    try testing.expectEqual(@as(f64, 32), c.as_sp_slider_snap(std.math.nan(f64), 32, 96, 2));
    try testing.expectEqual(@as(f64, 1.7), c.as_sp_slider_snap(1.0 + 7 * 0.1, 1.0, 2.5, 0.1));
    try testing.expectEqual(@as(f32, 0.5), c.as_sp_slider_fraction(64, 32, 96));
    try testing.expectEqual(@as(f32, 0), c.as_sp_slider_fraction(10, 32, 32));

    try testing.expectEqual(@as(f64, 80), c.as_sp_slider_value_at(32, 96, 2, 100, 200, 250));
    try testing.expectEqual(@as(f64, 32), c.as_sp_slider_value_at(32, 96, 2, 100, 200, 0));
    try testing.expectEqual(@as(f64, 96), c.as_sp_slider_value_at(32, 96, 2, 100, 200, 999));
    try testing.expectEqual(@as(f64, 32), c.as_sp_slider_value_at(32, 96, 2, 100, 0, 150));

    try testing.expectEqual(@as(f64, 50), c.as_sp_slider_key_step(48, 32, 96, 2, 1, 0));
    try testing.expectEqual(@as(f64, 46), c.as_sp_slider_key_step(48, 32, 96, 2, -1, 0));
    try testing.expectEqual(@as(f64, 68), c.as_sp_slider_key_step(48, 32, 96, 2, 1, 1));
    try testing.expectEqual(@as(f64, 96), c.as_sp_slider_key_step(94, 32, 96, 2, 1, 1));
    try testing.expectEqual(@as(f64, 1.9), c.as_sp_slider_key_step(1.8, 1.0, 2.5, 0.1, 1, 0));
    try testing.expectEqual(@as(f64, 2.0), c.as_sp_slider_key_step(1.0, 1.0, 2.5, 0.1, 1, 1));
    try testing.expectEqual(@as(f64, 2.5), c.as_sp_slider_key_step(1.8, 1.0, 2.5, 0.1, 1, 1));
    try testing.expectEqual(@as(f64, 20), c.as_sp_slider_key_step(0, 0, 200, 1, 1, 1));
}

test "A4 HSV and RGB convert both ways and hex input is strict #RRGGBB" {
    var r: u8 = 0;
    var g: u8 = 0;
    var b: u8 = 0;
    c.as_sp_hsv_to_rgb(0, 1, 1, &r, &g, &b);
    try testing.expectEqual([3]u8{ 255, 0, 0 }, [3]u8{ r, g, b });
    c.as_sp_hsv_to_rgb(120, 1, 1, &r, &g, &b);
    try testing.expectEqual([3]u8{ 0, 255, 0 }, [3]u8{ r, g, b });
    c.as_sp_hsv_to_rgb(-120, 1, 1, &r, &g, &b);
    try testing.expectEqual([3]u8{ 0, 0, 255 }, [3]u8{ r, g, b });
    c.as_sp_hsv_to_rgb(200, 0, 0.5, &r, &g, &b);
    try testing.expectEqual([3]u8{ 128, 128, 128 }, [3]u8{ r, g, b });

    const samples = [_][3]u8{ .{ 0x12, 0xAB, 0x34 }, .{ 0x00, 0x7A, 0xFF }, .{ 0xFF, 0x9F, 0x0A }, .{ 0x30, 0xB0, 0xC7 }, .{ 0, 0, 0 }, .{ 255, 255, 255 } };
    for (samples) |s| {
        var h: f32 = 0;
        var sat: f32 = 0;
        var v: f32 = 0;
        c.as_sp_rgb_to_hsv(s[0], s[1], s[2], &h, &sat, &v);
        try testing.expect(h >= 0 and h < 360);
        c.as_sp_hsv_to_rgb(h, sat, v, &r, &g, &b);
        try testing.expectEqual(s, [3]u8{ r, g, b });
    }

    try testing.expect(c.as_sp_parse_hex_w(L("#12ab34"), &r, &g, &b) != 0);
    try testing.expectEqual([3]u8{ 0x12, 0xAB, 0x34 }, [3]u8{ r, g, b });
    try testing.expect(c.as_sp_parse_hex_w(L(" 00FF7a "), &r, &g, &b) != 0);
    try testing.expectEqual([3]u8{ 0x00, 0xFF, 0x7A }, [3]u8{ r, g, b });
    try testing.expect(c.as_sp_parse_hex_w(L("#12G"), null, null, null) == 0);
    try testing.expect(c.as_sp_parse_hex_w(L("#12AB3"), null, null, null) == 0);
    try testing.expect(c.as_sp_parse_hex_w(L("#12AB345"), null, null, null) == 0);
    try testing.expect(c.as_sp_parse_hex_w(L(""), null, null, null) == 0);
    try testing.expect(c.as_sp_parse_hex_w(null, null, null, null) == 0);
}

test "A4 recent colors push to the front, dedupe case-insensitively and cap at 8" {
    var list = std.mem.zeroes([8][24]u8);
    var n: c_int = 0;
    n = c.as_sp_recent_colors_push(&list, n, 8, "#111111");
    n = c.as_sp_recent_colors_push(&list, n, 8, "#222222");
    try testing.expectEqual(@as(c_int, 2), n);
    try testing.expectEqualStrings("#222222", std.mem.sliceTo(&list[0], 0));
    n = c.as_sp_recent_colors_push(&list, n, 8, "#111111");
    try testing.expectEqual(@as(c_int, 2), n);
    try testing.expectEqualStrings("#111111", std.mem.sliceTo(&list[0], 0));
    try testing.expectEqualStrings("#222222", std.mem.sliceTo(&list[1], 0));
    n = c.as_sp_recent_colors_push(&list, n, 8, "#aaaaaa");
    n = c.as_sp_recent_colors_push(&list, n, 8, "#AAAAAA");
    try testing.expectEqual(@as(c_int, 3), n);
    try testing.expectEqualStrings("#AAAAAA", std.mem.sliceTo(&list[0], 0));

    const more = [_][*:0]const u8{ "#000001", "#000002", "#000003", "#000004", "#000005", "#000006" };
    for (more) |hex| n = c.as_sp_recent_colors_push(&list, n, 8, hex);
    try testing.expectEqual(@as(c_int, 8), n);
    try testing.expectEqualStrings("#000006", std.mem.sliceTo(&list[0], 0));
    try testing.expectEqualStrings("#111111", std.mem.sliceTo(&list[7], 0));
    for (list) |item| try testing.expect(!std.mem.eql(u8, "#222222", std.mem.sliceTo(&item, 0)));
}

test "A4 list drop index follows the pointer and clamps to the drag zone" {
    try testing.expectEqual(@as(c_int, 0), c.as_sp_list_drop_index(100, 44, 120, 0, 5));
    try testing.expectEqual(@as(c_int, 3), c.as_sp_list_drop_index(100, 44, 100 + 44 * 3 + 10, 0, 5));
    try testing.expectEqual(@as(c_int, 0), c.as_sp_list_drop_index(100, 44, -500, 0, 5));
    try testing.expectEqual(@as(c_int, 5), c.as_sp_list_drop_index(100, 44, 9999, 0, 5));
    try testing.expectEqual(@as(c_int, 3), c.as_sp_list_drop_index(100, 44, 9999, 0, 3));
    try testing.expectEqual(@as(c_int, 4), c.as_sp_list_drop_index(100, 44, 0, 4, 5));
    try testing.expectEqual(@as(c_int, 2), c.as_sp_list_drop_index(100, 0, 300, 2, 5));
}

test "A4 tween table snaps first, eases toward new targets and snaps when disabled" {
    const t = try testing.allocator.create(c.SpAnimTable);
    defer testing.allocator.destroy(t);
    c.sp_anim_reset(t);

    c.sp_anim_frame(t, 1.0, 1);
    try testing.expectEqual(@as(f32, 0), c.sp_anim_track(t, 7, 0, 0.2, c.SP_EASE_OUT));
    try testing.expect(t.active == 0);

    c.sp_anim_frame(t, 2.0, 1);
    try testing.expectEqual(@as(f32, 0), c.sp_anim_track(t, 7, 1, 0.2, c.SP_EASE_OUT));
    try testing.expect(t.active != 0);
    c.sp_anim_frame(t, 2.1, 1);
    const mid = c.sp_anim_track(t, 7, 1, 0.2, c.SP_EASE_OUT);
    try testing.expect(mid > 0.5 and mid < 1.0);
    c.sp_anim_frame(t, 2.3, 1);
    try testing.expectEqual(@as(f32, 1), c.sp_anim_track(t, 7, 1, 0.2, c.SP_EASE_OUT));
    try testing.expect(t.active == 0);

    c.sp_anim_frame(t, 3.0, 0);
    try testing.expectEqual(@as(f32, 5), c.sp_anim_track(t, 7, 5, 0.2, c.SP_EASE_SPRING));
    try testing.expect(t.active == 0);

    c.sp_anim_forget(t, 7);
    c.sp_anim_frame(t, 4.0, 1);
    try testing.expectEqual(@as(f32, -3), c.sp_anim_track(t, 7, -3, 0.2, c.SP_EASE_OUT));

    try testing.expectEqual(@as(f32, 0), c.sp_anim_ease(c.SP_EASE_OUT, 0));
    try testing.expectApproxEqAbs(@as(f32, 1), c.sp_anim_ease(c.SP_EASE_OUT, 1), 0.001);
    try testing.expectApproxEqAbs(@as(f32, 1), c.sp_anim_ease(c.SP_EASE_SPRING, 1), 0.001);
    var overshoot: f32 = 0;
    var i: usize = 1;
    while (i < 20) : (i += 1) overshoot = @max(overshoot, c.sp_anim_ease(c.SP_EASE_SPRING, @as(f32, @floatFromInt(i)) / 20.0));
    try testing.expect(overshoot > 1.0);
}

test "A4 settings widgets page routes and recent colors round-trip through config" {
    try testing.expectEqual(@as(c_int, c.AS_SETTINGS_PAGE_WIDGETS), @as(c_int, @intCast(c.as_settings_parse_page("widgets"))));
    try testing.expectEqualStrings("widgets", std.mem.sliceTo(c.as_settings_page_name(c.AS_SETTINGS_PAGE_WIDGETS), 0));

    const alloc = testing.allocator;
    const cfg = try alloc.create(c.AsConfig);
    defer alloc.destroy(cfg);
    const reparsed = try alloc.create(c.AsConfig);
    defer alloc.destroy(reparsed);
    c.as_config_init_defaults(cfg);
    try testing.expectEqual(@as(c_int, 0), cfg.appearance.recent_color_count);

    const sample =
        \\{ "appearance": { "recentColors": ["#12AB34", "nope", "#ffffff", null] } }
    ;
    try testing.expect(c.as_config_parse_json(sample.ptr, sample.len, cfg) != 0);
    try testing.expectEqual(@as(c_int, 2), cfg.appearance.recent_color_count);
    try testing.expectEqualStrings("#12AB34", std.mem.sliceTo(&cfg.appearance.recent_colors[0], 0));
    try testing.expectEqualStrings("#ffffff", std.mem.sliceTo(&cfg.appearance.recent_colors[1], 0));

    const needed = c.as_config_serialize_json(cfg, null, 0);
    const out = try alloc.alloc(u8, needed + 16);
    defer alloc.free(out);
    const written = c.as_config_serialize_json(cfg, out.ptr, out.len);
    try testing.expect(std.mem.indexOf(u8, out[0..written], "\"recentColors\": [\"#12AB34\", \"#ffffff\"]") != null);
    try testing.expect(c.as_config_parse_json(out.ptr, written, reparsed) != 0);
    try testing.expectEqual(@as(c_int, 2), reparsed.appearance.recent_color_count);
    try testing.expectEqualStrings("#ffffff", std.mem.sliceTo(&reparsed.appearance.recent_colors[1], 0));
}

test "A5 built-in themes export and import with their six materials and sizes" {
    const cfg = try testing.allocator.create(c.AsConfig);
    defer testing.allocator.destroy(cfg);
    c.as_config_init_defaults(cfg);
    for (0..c.AS_BUILTIN_PRESET_COUNT) |idx| {
        var preset: c.AsAppearancePreset = undefined;
        var copy: c.AsAppearancePreset = undefined;
        try testing.expect(c.as_settings_builtin_preset(@intCast(idx), &preset) != 0);
        var json: [4096]u8 = undefined;
        const len = c.as_aquatheme_serialize(&preset, &json, json.len);
        try testing.expect(len > 0 and len < json.len);
        try testing.expect(c.as_aquatheme_parse(&json, len, &copy) != 0);
        c.as_settings_apply_preset(cfg, &preset);
        try testing.expect(c.as_settings_matches_preset(cfg, &copy) != 0);
        try testing.expectEqual(@as(u8, 0), @as(u8, @bitCast(copy.id[0])));
        try testing.expectEqualSlices(u16, std.mem.sliceTo(&preset.name, 0), std.mem.sliceTo(&copy.name, 0));
    }
}

test "A5 theme validation requires both surfaces and normalizes out-of-range fields" {
    var p: c.AsAppearancePreset = undefined;
    const invalid = [_][]const u8{
        "{}",
        "{\"name\":\"x\",\"dock\":{}}",
        "{\"name\":\"\",\"menuBar\":{},\"dock\":{}}",
        "{\"name\":\"x\",\"menuBar\":{},\"dock\":{}} junk",
    };
    for (invalid) |json| try testing.expect(c.as_aquatheme_parse(json.ptr, json.len, &p) == 0);
    const valid =
        \\{"name":"x","menuBar":{"opacity":500},"dock":{"cornerRadius":-5},
        \\"dockSize":{"iconSize":400,"magnificationMaxScale":0.25,"padding":"wrong"},
        \\"menuBarSize":{"height":123},"unrecognized":[25]}
    ;
    try testing.expect(c.as_aquatheme_parse(valid.ptr, valid.len, &p) != 0);
    try testing.expectEqual(@as(c_int, 100), p.menu_bar.opacity);
    try testing.expectEqual(@as(c_int, 0), p.dock.corner_radius);
    try testing.expectEqual(@as(c_int, 96), p.dock_icon_size);
    try testing.expectEqual(@as(f64, 1), p.dock_magnification_max_scale);
    try testing.expectEqual(@as(c_int, 40), p.menu_bar_height);
}

test "A5 versioned live appearance preview rejects malformed payloads" {
    const cfg = try testing.allocator.create(c.AsConfig);
    defer testing.allocator.destroy(cfg);
    c.as_config_init_defaults(cfg);
    var p: c.AsAppearancePreview = undefined;
    var decoded: c.AsAppearancePreview = undefined;
    const flags = c.AS_PREVIEW_DOCK | c.AS_PREVIEW_SIZE;
    c.as_settings_preview_capture(cfg, flags, &p);
    p.dock.opacity = 57;
    try testing.expect(c.as_settings_preview_decode(&p, @sizeOf(c.AsAppearancePreview), &decoded) != 0);
    try testing.expectEqual(@as(c_uint, flags), decoded.flags);
    try testing.expectEqual(@as(c_int, 57), decoded.dock.opacity);
    try testing.expect(c.as_settings_preview_decode(&p, @sizeOf(c.AsAppearancePreview) - 1, &decoded) == 0);
    p.version = 2;
    try testing.expect(c.as_settings_preview_decode(&p, @sizeOf(c.AsAppearancePreview), &decoded) == 0);
    p.version = 1;
    p.flags |= 0x80000000;
    try testing.expect(c.as_settings_preview_decode(&p, @sizeOf(c.AsAppearancePreview), &decoded) == 0);
    p.flags = flags;
    p.dock_scale = std.math.nan(f64);
    try testing.expect(c.as_settings_preview_decode(&p, @sizeOf(c.AsAppearancePreview), &decoded) == 0);
}

test "A6 floating menu bar is opt-in and its settings round-trip" {
    const cfg = try testing.allocator.create(c.AsConfig);
    defer testing.allocator.destroy(cfg);
    const empty = "{}";
    try testing.expect(c.as_config_parse_json(empty.ptr, empty.len, cfg) != 0);
    try testing.expectEqual(@as(c_int, 0), cfg.menu_bar.floating);
    const floating =
        \\{"menuBar":{"style":"floating","height":40},"appearance":{"menuBar":{"cornerRadius":12}}}
    ;
    try testing.expect(c.as_config_parse_json(floating.ptr, floating.len, cfg) != 0);
    try testing.expect(cfg.menu_bar.floating != 0);
    try testing.expectEqual(@as(c_int, 40), cfg.menu_bar.height);
    const n = c.as_config_serialize_json(cfg, null, 0);
    const buf = try testing.allocator.alloc(u8, n + 1);
    defer testing.allocator.free(buf);
    try testing.expectEqual(n, c.as_config_serialize_json(cfg, buf.ptr, buf.len));
    try testing.expect(c.as_config_parse_json(buf.ptr, n, cfg) != 0);
    try testing.expect(cfg.menu_bar.floating != 0);
    try testing.expectEqual(@as(c_int, 12), cfg.appearance.menu_bar.corner_radius);
}

test "notes JSON preserves Unicode and sticky state and rejects invalid replacements" {
    var store = std.mem.zeroes(c.AsNoteStore);
    c.as_notes_store_init(&store);
    defer c.as_notes_store_free(&store);
    const sample =
        \\{"version":1,"seededWelcome":true,"items":[{"id":"memo-1","title":"冬日\uD83D\uDE00",
        \\"preview":"引号 \" 和换行\n","folder":"行程","color":4,"pinned":true,"stickyOpen":true,
        \\"stickyTopmost":true,"stickyCollapsed":true,"stickyX":-860,"stickyY":21,"stickyW":340,
        \\"stickyH":246,"createdAt":1796192000001,"updatedAt":1796192000002,"fontSizePt":18,
        \\"future":{"size":[1,-1.4e+12,null]}}]}
    ;
    try testing.expect(c.as_notes_store_parse_json(sample.ptr, sample.len, &store) != 0);
    try testing.expectEqual(@as(c_int, 1), store.count);
    const note = store.items[0];
    try testing.expectEqualSlices(u16, L("冬日😀"), std.mem.sliceTo(&note.title, 0));
    try testing.expectEqualSlices(u16, L("引号 \" 和换行\n"), std.mem.sliceTo(&note.preview, 0));
    try testing.expectEqual(@as(c_int, -860), note.sticky_x);
    try testing.expectEqual(@as(u64, 1796192000002), note.updated_at);
    try testing.expect(note.sticky_open != 0 and note.sticky_topmost != 0 and note.sticky_collapsed != 0 and note.pinned != 0);

    var len: usize = 0;
    const encoded = c.as_notes_store_serialize_json(&store, &len);
    try testing.expect(encoded != null and len > 0);
    defer std.c.free(encoded);
    try testing.expect(c.as_notes_store_parse_json(encoded, len, &store) != 0);
    try testing.expectEqualSlices(u16, L("行程"), std.mem.sliceTo(&store.items[0].folder, 0));
    try testing.expectEqual(@as(c_int, 18), store.items[0].font_size_pt);
    try testing.expect(store.seeded_welcome != 0);

    const bad = [_][]const u8{
        "{\"version\":2,\"items\":[]}",
        "{\"items\":[{\"id\":\"../elsewhere\"}]}",
        "{\"items\":[{\"id\":\"ABC\"},{\"id\":\"abc\"}]}",
        "{\"items\":[{\"id\":\"safe\",\"title\":\"\\uD83D\"}]}",
        "{\"items\":[]} trailing",
    };
    for (bad) |json| {
        try testing.expect(c.as_notes_store_parse_json(json.ptr, json.len, &store) == 0);
        try testing.expectEqualStrings("memo-1", std.mem.sliceTo(&store.items[0].id, 0));
    }
}

test "notes checklist conversion round-trips indentation and CRLF and counts Unicode scalars" {
    const original = L("标题😀\r\n  ☐ 甲\r\n\t☑ 乙\r\n普通段落");
    const md = c.as_notes_text_to_markdown(original);
    try testing.expect(md != null);
    defer std.c.free(md);
    try testing.expectEqualSlices(u16, L("标题😀\r\n  - [ ] 甲\r\n\t- [x] 乙\r\n普通段落"), std.mem.span(@as([*:0]u16, @ptrCast(md))));
    const converted = c.as_notes_markdown_to_text(md);
    try testing.expect(converted != null);
    defer std.c.free(converted);
    try testing.expectEqualSlices(u16, original, std.mem.span(@as([*:0]u16, @ptrCast(converted))));

    var chars: c_int = 0;
    var lines: c_int = 0;
    c.as_notes_count_stats(L("甲😀\r\n乙\n丙"), &chars, &lines);
    try testing.expectEqual(@as(c_int, 4), chars);
    try testing.expectEqual(@as(c_int, 3), lines);
}

test "quick note hotkey and Dock pin respect defaults and an existing custom layout" {
    const alloc = testing.allocator;
    const cfg = try alloc.create(c.AsConfig);
    defer alloc.destroy(cfg);
    c.as_config_init_defaults(cfg);
    try testing.expectEqualStrings("Alt+N", std.mem.sliceTo(&cfg.notes.hotkey, 0));
    try testing.expectEqual(@as(c_int, 4), cfg.dock.pinned_count);
    try testing.expectEqualSlices(u16, L("app.explorer"), std.mem.sliceTo(&cfg.dock.pinned[1].id, 0));
    const pin = cfg.dock.pinned[2];
    try testing.expectEqualSlices(u16, L("app.notes"), std.mem.sliceTo(&pin.id, 0));
    try testing.expectEqualSlices(u16, L("notes"), std.mem.sliceTo(&pin.target, 0));
    try testing.expectEqualSlices(u16, L("internal"), std.mem.sliceTo(&pin.kind, 0));
    try testing.expectEqualSlices(u16, L("app.settings"), std.mem.sliceTo(&cfg.dock.pinned[3].id, 0));
    var mods: c_uint = 0;
    var vk: c_uint = 0;
    try testing.expect(c.as_hotkey_parse(&cfg.notes.hotkey, &mods, &vk) != 0);
    try testing.expectEqual(@as(c_uint, c.MOD_ALT), mods);
    try testing.expectEqual(@as(c_uint, 'N'), vk);

    const old = "{\"dock\":{\"pinned\":[]}}";
    try testing.expect(c.as_config_parse_json(old.ptr, old.len, cfg) != 0);
    try testing.expectEqualStrings("Alt+N", std.mem.sliceTo(&cfg.notes.hotkey, 0));
    try testing.expectEqual(@as(c_int, 0), cfg.dock.pinned_count);
    try testing.expect(c.as_config_upgrade_dock_notes(cfg) != 0);
    try testing.expect(cfg.dock.notes_pin_migrated != 0);
    try testing.expectEqual(@as(c_int, 0), cfg.dock.pinned_count);
    const custom = "{\"notes\":{\"hotkey\":\"Ctrl+Shift+J\"},\"dock\":{\"pinned\":[]}}";
    try testing.expect(c.as_config_parse_json(custom.ptr, custom.len, cfg) != 0);
    const needed = c.as_config_serialize_json(cfg, null, 0);
    const out = try alloc.alloc(u8, needed + 1);
    defer alloc.free(out);
    try testing.expectEqual(needed, c.as_config_serialize_json(cfg, out.ptr, out.len));
    try testing.expect(c.as_config_parse_json(out.ptr, needed, cfg) != 0);
    try testing.expectEqualStrings("Ctrl+Shift+J", std.mem.sliceTo(&cfg.notes.hotkey, 0));
    try testing.expectEqual(@as(c_int, 0), cfg.dock.pinned_count);
}

test "Dock migration replaces Windows Notepad at its original position only once" {
    const config =
        \\{"dock":{"pinned":[
        \\  {"id":"app.launchpad","kind":"internal","target":"launchpad"},
        \\  {"id":"app.notes","kind":"internal","target":"notes"},
        \\  {"id":"thirdparty.notepad","name":"记事本","kind":"exe","target":"C:\\Tools\\Notepad.exe"},
        \\  {"id":"pin:af:Microsoft.WindowsNotepad_8wekyb3d8bbwe!App","name":"记事本","kind":"uwp",
        \\   "target":"shell:AppsFolder\\Microsoft.WindowsNotepad_8wekyb3d8bbwe!App"},
        \\  {"id":"app.settings","kind":"internal","target":"settings"},
        \\  {"id":"file:project","kind":"document","target":"D:\\Projects\\plan.pdf","zone":"files"}
        \\]}}
    ;
    const alloc = testing.allocator;
    const cfg = try alloc.create(c.AsConfig);
    defer alloc.destroy(cfg);
    try testing.expect(c.as_config_parse_json(config.ptr, config.len, cfg) != 0);
    try testing.expect(cfg.dock.notes_pin_migrated == 0);
    const notepad = cfg.dock.pinned[3];

    try testing.expect(c.as_config_upgrade_dock_notes(cfg) != 0);
    try testing.expect(cfg.dock.notes_pin_migrated != 0);
    const expected = [_][]const u16{ L("app.launchpad"), L("thirdparty.notepad"), L("app.notes"), L("app.settings"), L("file:project") };
    try testing.expectEqual(@as(c_int, expected.len), cfg.dock.pinned_count);
    for (expected, 0..) |id, i| {
        try testing.expectEqualSlices(u16, id, std.mem.sliceTo(&cfg.dock.pinned[i].id, 0));
    }
    try testing.expectEqualSlices(u16, L("C:\\Tools\\Notepad.exe"), std.mem.sliceTo(&cfg.dock.pinned[1].target, 0));
    try testing.expectEqualSlices(u16, L("internal.notes"), std.mem.sliceTo(&cfg.dock.pinned[2].icon_cache_key, 0));
    try testing.expectEqualSlices(u16, L("files"), std.mem.sliceTo(&cfg.dock.pinned[4].zone, 0));

    cfg.dock.pinned[expected.len] = notepad;
    cfg.dock.pinned_count += 1;
    const needed = c.as_config_serialize_json(cfg, null, 0);
    const out = try alloc.alloc(u8, needed + 1);
    defer alloc.free(out);
    try testing.expectEqual(needed, c.as_config_serialize_json(cfg, out.ptr, out.len));
    try testing.expect(c.as_config_parse_json(out.ptr, needed, cfg) != 0);
    try testing.expect(cfg.dock.notes_pin_migrated != 0);
    try testing.expect(c.as_config_upgrade_dock_notes(cfg) == 0);
    try testing.expectEqual(@as(c_int, expected.len + 1), cfg.dock.pinned_count);
    try testing.expectEqualSlices(u16, std.mem.sliceTo(&notepad.id, 0), std.mem.sliceTo(&cfg.dock.pinned[expected.len].id, 0));
}

test "notes persist paired body formats, search content and keep linked text when removed" {
    const alloc = testing.allocator;
    const temp = try std.process.getEnvVarOwned(alloc, "TEMP");
    defer alloc.free(temp);
    const root = try std.fmt.allocPrint(alloc, "{s}\\aquashell-notes-unit-{d}", .{ temp, std.time.milliTimestamp() });
    defer alloc.free(root);
    try std.fs.cwd().makePath(root);
    defer std.fs.cwd().deleteTree(root) catch {};
    const wide = try std.unicode.utf8ToUtf16LeAllocZ(alloc, root);
    defer alloc.free(wide);
    var dir = try std.fs.cwd().openDir(root, .{});
    defer dir.close();
    const linked = try std.fmt.allocPrint(alloc, "{s}\\外部.txt", .{root});
    defer alloc.free(linked);
    const linked_w = try std.unicode.utf8ToUtf16LeAllocZ(alloc, linked);
    defer alloc.free(linked_w);
    const utf16 = "\xfe\xff\x00\x41\x4e\x2d\xd8\x3d\xde\x00";
    try dir.writeFile(.{ .sub_path = "外部.txt", .data = utf16 });
    const decoded = c.as_notes_load_plain_file(linked_w.ptr);
    try testing.expect(decoded != null);
    defer std.c.free(decoded);
    try testing.expectEqualSlices(u16, L("A中😀"), std.mem.span(@as([*:0]u16, @ptrCast(decoded))));
    try testing.expect(c.as_notes_update_linked_file(linked_w.ptr, L("B中😀")) != 0);
    const preserved_utf16 = try dir.readFileAlloc(alloc, "外部.txt", 32);
    defer alloc.free(preserved_utf16);
    try testing.expectEqualStrings("\xfe\xff\x00\x42\x4e\x2d\xd8\x3d\xde\x00", preserved_utf16);
    try testing.expect(c.as_notes_save_plain_file(linked_w.ptr, L("A中😀")) != 0);
    const utf8 = try dir.readFileAlloc(alloc, "外部.txt", 32);
    defer alloc.free(utf8);
    try testing.expectEqualStrings("A中😀", utf8);

    const markdown = try std.fmt.allocPrint(alloc, "{s}\\linked.md", .{root});
    defer alloc.free(markdown);
    const md_path = try std.unicode.utf8ToUtf16LeAllocZ(alloc, markdown);
    defer alloc.free(md_path);
    const md_original = "\xef\xbb\xbf# Title\n- [ ] 新任务\r\n**保留 Markdown**\n";
    try dir.writeFile(.{ .sub_path = "linked.md", .data = md_original });
    try testing.expect(c.as_notes_update_linked_file(md_path.ptr, L("# Title\r\n- [ ] 新任务\r\n**保留 Markdown**\r\n")) != 0);
    const unchanged = try dir.readFileAlloc(alloc, "linked.md", 128);
    defer alloc.free(unchanged);
    try testing.expectEqualStrings(md_original, unchanged);
    try testing.expect(c.as_notes_update_linked_file(md_path.ptr, L("# Title\r\n- [x] 新任务\r\n**保留 Markdown**\r\n")) != 0);
    const edited = try dir.readFileAlloc(alloc, "linked.md", 128);
    defer alloc.free(edited);
    try testing.expectEqualStrings("\xef\xbb\xbf# Title\n- [x] 新任务\r\n**保留 Markdown**\n", edited);

    var store = std.mem.zeroes(c.AsNoteStore);
    defer c.as_notes_store_free(&store);
    const note = c.as_notes_store_create(&store, L("项目"), c.AS_NOTE_COLOR_GREEN, 16);
    try testing.expect(note != null);
    const id = note.*.id;
    const body = L("计划\r\n摘要\r\n正文里有 Roadmap");
    const rtf = "{\\rtf1\\ansi Roadmap}";
    c.as_notes_extract_title_preview(body, &note.*.title, note.*.title.len, &note.*.preview, note.*.preview.len);
    try testing.expect(c.as_notes_save_body(wide.ptr, &id, rtf, rtf.len, body) != 0);
    const invalid_utf16 = [_:0]u16{0xd800};
    try testing.expect(c.as_notes_save_body(wide.ptr, &id, rtf, rtf.len, &invalid_utf16) == 0);
    const recovered = c.as_notes_load_body_text(wide.ptr, &id);
    try testing.expect(recovered != null);
    defer std.c.free(recovered);
    try testing.expectEqualSlices(u16, body, std.mem.span(@as([*:0]u16, @ptrCast(recovered))));
    var rtf_len: usize = 0;
    const recovered_rtf = c.as_notes_load_body_rtf(wide.ptr, &id, &rtf_len);
    try testing.expect(recovered_rtf != null);
    defer std.c.free(recovered_rtf);
    try testing.expectEqualStrings(rtf, recovered_rtf[0..rtf_len]);

    const title_match = c.as_notes_store_create(&store, L(""), c.AS_NOTE_COLOR_DEFAULT, 12);
    try testing.expect(title_match != null);
    const title = L("Roadmap 讨论");
    @memcpy(title_match.*.title[0..title.len], title);
    title_match.*.title[title.len] = 0;
    const title_id = title_match.*.id;
    const external = c.as_notes_store_create(&store, L(""), c.AS_NOTE_COLOR_DEFAULT, 12);
    try testing.expect(external != null);
    @memcpy(external.*.external_path[0..linked_w.len], linked_w);
    external.*.external_path[linked_w.len] = 0;
    external.*.is_plain_file = 1;
    const external_id = external.*.id;
    try testing.expect(c.as_notes_store_save(&store, wide.ptr) != 0);

    var hits: [3]c.AsNoteSearchHit = undefined;
    try testing.expectEqual(@as(c_int, 2), c.as_notes_search_disk(wide.ptr, L(" roadmap "), &hits, hits.len));
    try testing.expectEqualStrings(std.mem.sliceTo(&title_id, 0), std.mem.sliceTo(&hits[0].id, 0));
    try testing.expectEqualStrings(std.mem.sliceTo(&id, 0), std.mem.sliceTo(&hits[1].id, 0));
    try testing.expectEqualSlices(u16, L("正文里有 Roadmap"), std.mem.sliceTo(&hits[1].snippet, 0));

    var results: [4]c.AsSpotlightResult = undefined;
    const results_count = c.as_spotlight_search_with_notes(L("roadmap"), 0, null, null, 0, null, null, &hits, 2, &results, results.len);
    try testing.expectEqual(@as(c_int, 2), results_count);
    try testing.expectEqual(@as(c_uint, c.AS_SR_NOTE), results[0].kind);
    try testing.expectEqualStrings(std.mem.sliceTo(&title_id, 0), std.mem.sliceTo(&results[0].note_id, 0));

    store.items[@intCast(c.as_notes_store_find(&store, &id))].deleted = 1;
    try testing.expect(c.as_notes_store_save(&store, wide.ptr) != 0);
    try testing.expectEqual(@as(c_int, 1), c.as_notes_search_disk(wide.ptr, L("roadmap"), &hits, hits.len));
    try testing.expect(c.as_notes_store_remove_permanent(&store, wide.ptr, &external_id) != 0);
    try dir.access("外部.txt", .{});
    try testing.expect(c.as_notes_store_remove_permanent(&store, wide.ptr, &id) != 0);
    try testing.expect(c.as_notes_load_body_text(wide.ptr, &id) == null);
}
