const std = @import("std");
const testing = std.testing;
const support = @import("test_support.zig");
const c = support.c;
const L = support.L;
const setWide = support.setWide;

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
