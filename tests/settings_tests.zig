const std = @import("std");
const testing = std.testing;
const support = @import("test_support.zig");
const c = support.c;
const L = support.L;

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
