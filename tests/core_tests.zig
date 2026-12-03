const std = @import("std");
const testing = std.testing;
const support = @import("test_support.zig");
const c = support.c;
const L = support.L;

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
    const argv_preview = [_][*:0]const u16{ L("AquaShell.exe"), L("--selftest-quick-look") };
    const parsed_preview = c.as_cli_parse(@intCast(argv_preview.len), @ptrCast(&argv_preview));
    try testing.expect(parsed_preview.self_test_quick_look != 0);
    try testing.expect(parsed_preview.self_test == 0 and parsed_preview.unknown_arg == 0);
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
    try testing.expect(cfg.general.quick_look != 0);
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

    cfg.general.quick_look = 0;
    var serialized: [16384]u8 = undefined;
    const written = c.as_config_serialize_json(&cfg, &serialized, serialized.len);
    try testing.expect(written > 100 and written < serialized.len);
    const out_slice = serialized[0..written];
    try testing.expect(std.mem.indexOf(u8, out_slice, "\"customPluginBlock\"") != null);
    try testing.expect(std.mem.indexOf(u8, out_slice, "quickLookCompatibility") == null);

    var reparsed: c.AsConfig = undefined;
    try testing.expect(c.as_config_parse_json(out_slice.ptr, out_slice.len, &reparsed) != 0);
    try testing.expectEqual(@as(c_uint, c.AS_THEME_DARK), reparsed.general.theme);
    try testing.expect(reparsed.dock.auto_hide != 0);
    try testing.expectEqual(@as(c_int, 0), reparsed.general.quick_look);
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

test "crash dump path builder formats timestamped pid filename" {
    var st = std.mem.zeroes(c.SYSTEMTIME);
    st.wYear = 2026;
    st.wMonth = 12;
    st.wDay = 2;
    st.wHour = 4;
    st.wMinute = 5;
    st.wSecond = 9;

    var out: [260]u16 = std.mem.zeroes([260]u16);
    try testing.expect(c.as_crash_dump_build_path(L("C:\\Temp\\logs\\"), &st, 4321, &out, out.len) != 0);
    try testing.expectEqualSlices(u16, L("C:\\Temp\\logs\\crash-20261202-040509-pid4321.dmp"), std.mem.sliceTo(&out, 0));

    try testing.expect(c.as_crash_dump_build_path(L(""), &st, 1, &out, out.len) == 0);
    try testing.expect(c.as_crash_dump_build_path(L("C:\\Temp"), null, 1, &out, out.len) == 0);
}

test "crash dump writes valid MDMP header and prunes older dumps" {
    var tmp = testing.tmpDir(.{ .iterate = true });
    defer tmp.cleanup();

    const dir_utf8 = try tmp.dir.realpathAlloc(testing.allocator, ".");
    defer testing.allocator.free(dir_utf8);
    const dir_w = try std.unicode.utf8ToUtf16LeAllocZ(testing.allocator, dir_utf8);
    defer testing.allocator.free(dir_w);

    var st = std.mem.zeroes(c.SYSTEMTIME);
    st.wYear = 2026;
    st.wMonth = 12;
    st.wDay = 2;
    st.wHour = 12;
    st.wMinute = 0;
    st.wSecond = 1;

    var dump_path: [512]u16 = std.mem.zeroes([512]u16);
    try testing.expect(c.as_crash_dump_build_path(dir_w.ptr, &st, 999, &dump_path, dump_path.len) != 0);
    try testing.expect(c.as_crash_dump_write_to_path(&dump_path, null) != 0);

    const dump_file = try tmp.dir.openFile("crash-20261202-120001-pid999.dmp", .{});
    defer dump_file.close();
    var magic: [4]u8 = undefined;
    try testing.expectEqual(@as(usize, 4), try dump_file.readAll(&magic));
    try testing.expectEqualStrings("MDMP", &magic);

    // Create additional crash dumps + an unrelated log file and verify retention cap
    const extra_names = [_][]const u8{
        "crash-20261202-120002-pid1.dmp",
        "crash-20261202-120003-pid1.dmp",
        "crash-20261202-120004-pid1.dmp",
        "crash-20261202-120005-pid1.dmp",
        "crash-20261202-120006-pid1.dmp",
        "crash-20261202-120007-pid1.dmp",
    };
    for (extra_names) |name| {
        const f = try tmp.dir.createFile(name, .{});
        defer f.close();
        try f.writeAll("test");
    }
    const keep_log = try tmp.dir.createFile("aquashell-20261202.log", .{});
    keep_log.close();

    // Give deterministic ascending write times by touching isn't needed if equal mtime uses name tie-breaker;
    // since crash-20261202-120001 was written first, prune(5) must remove 2 files and keep 5 dumps + the log file.
    const deleted = c.as_crash_dump_prune(dir_w.ptr, c.AS_CRASH_DUMP_MAX_FILES);
    try testing.expectEqual(@as(c_int, 2), deleted);

    // Unrelated log file must remain untouched
    try tmp.dir.access("aquashell-20261202.log", .{});
    // Remaining dump count must be exactly AS_CRASH_DUMP_MAX_FILES (5)
    var remaining_dumps: usize = 0;
    var it = tmp.dir.iterate();
    while (try it.next()) |entry| {
        if (std.mem.startsWith(u8, entry.name, "crash-") and std.mem.endsWith(u8, entry.name, ".dmp")) {
            remaining_dumps += 1;
        }
    }
    try testing.expectEqual(@as(usize, c.AS_CRASH_DUMP_MAX_FILES), remaining_dumps);
}
