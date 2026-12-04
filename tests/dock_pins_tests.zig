const std = @import("std");
const testing = std.testing;
const support = @import("test_support.zig");
const c = support.c;
const L = support.L;
const setWide = support.setWide;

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

test "Dock clicks minimize the frontmost window by default and honor explicit opt-out" {
    const cfg = try testing.allocator.create(c.AsConfig);
    defer testing.allocator.destroy(cfg);
    const legacy = "{}";
    try testing.expect(c.as_config_parse_json(legacy.ptr, legacy.len, cfg) != 0);
    try testing.expect(cfg.dock.click_minimizes_if_frontmost != 0);

    const opt_out = "{\"dock\":{\"clickMinimizesIfFrontmost\":false}}";
    try testing.expect(c.as_config_parse_json(opt_out.ptr, opt_out.len, cfg) != 0);
    const json = try testing.allocator.alloc(u8, c.as_config_serialize_json(cfg, null, 0) + 1);
    defer testing.allocator.free(json);
    const written = c.as_config_serialize_json(cfg, json.ptr, json.len);
    try testing.expect(c.as_config_parse_json(json.ptr, written, cfg) != 0);
    try testing.expect(cfg.dock.click_minimizes_if_frontmost == 0);
}

test "Dock window animation defaults to scale and round trips every style" {
    const cfg = try testing.allocator.create(c.AsConfig);
    defer testing.allocator.destroy(cfg);
    const legacy = "{}";
    try testing.expect(c.as_config_parse_json(legacy.ptr, legacy.len, cfg) != 0);
    try testing.expectEqual(@as(c_uint, c.AS_DOCK_WINDOW_ANIMATION_SCALE), cfg.dock.window_animation);

    const styles = [_]struct { name: []const u8, value: c_uint }{
        .{ .name = "scale", .value = c.AS_DOCK_WINDOW_ANIMATION_SCALE },
        .{ .name = "genie", .value = c.AS_DOCK_WINDOW_ANIMATION_GENIE },
        .{ .name = "fade", .value = c.AS_DOCK_WINDOW_ANIMATION_FADE },
        .{ .name = "off", .value = c.AS_DOCK_WINDOW_ANIMATION_OFF },
    };
    for (styles) |style| {
        var input: [96]u8 = undefined;
        const json = try std.fmt.bufPrint(&input, "{{\"dock\":{{\"windowAnimation\":\"{s}\"}}}}", .{style.name});
        try testing.expect(c.as_config_parse_json(json.ptr, json.len, cfg) != 0);
        try testing.expectEqual(style.value, cfg.dock.window_animation);
        const output = try testing.allocator.alloc(u8, c.as_config_serialize_json(cfg, null, 0) + 1);
        defer testing.allocator.free(output);
        const written = c.as_config_serialize_json(cfg, output.ptr, output.len);
        const field = try std.fmt.bufPrint(&input, "\"windowAnimation\": \"{s}\"", .{style.name});
        try testing.expect(std.mem.indexOf(u8, output[0..written], field) != null);
        try testing.expect(c.as_config_parse_json(output.ptr, written, cfg) != 0);
        try testing.expectEqual(style.value, cfg.dock.window_animation);
    }

    const unsupported = "{\"dock\":{\"windowAnimation\":\"future-style\"}}";
    try testing.expect(c.as_config_parse_json(unsupported.ptr, unsupported.len, cfg) != 0);
    try testing.expectEqual(@as(c_uint, c.AS_DOCK_WINDOW_ANIMATION_SCALE), cfg.dock.window_animation);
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

test "dock window motion OFF returns empty frame and clamps out-of-range progress" {
    const win = c.RECT{ .left = 100, .top = 80, .right = 900, .bottom = 680 };
    const icon = c.RECT{ .left = 476, .top = 980, .right = 524, .bottom = 1028 };

    const off = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_OFF, 0, 0, 0.5);
    try testing.expectEqual(@as(c_int, 0), off.count);
    try testing.expectEqual(@as(u8, 0), off.opacity);

    const neg = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_SCALE, 0, 0, -0.5);
    const zero = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_SCALE, 0, 0, 0.0);
    try testing.expectEqual(zero.count, neg.count);
    try testing.expectEqual(zero.opacity, neg.opacity);
    try testing.expectEqual(zero.band[0], neg.band[0]);

    const over = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_SCALE, 1, 0, 1.5);
    const one = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_SCALE, 1, 0, 1.0);
    try testing.expectEqual(one.count, over.count);
    try testing.expectEqual(one.opacity, over.opacity);
    try testing.expectEqual(one.band[0], over.band[0]);
}

test "dock window motion SCALE interpolates endpoints for open, minimize, and cold open" {
    const win = c.RECT{ .left = 100, .top = 80, .right = 900, .bottom = 680 };
    const icon = c.RECT{ .left = 476, .top = 980, .right = 524, .bottom = 1028 };

    const open_start = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_SCALE, 0, 0, 0.0);
    const open_end = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_SCALE, 0, 0, 1.0);
    try testing.expectEqual(@as(c_int, 1), open_start.count);
    try testing.expectEqual(icon, open_start.band[0]);
    try testing.expectEqual(@as(u8, 255), open_start.opacity);
    try testing.expectEqual(win, open_end.band[0]);
    try testing.expectEqual(@as(u8, 255), open_end.opacity);

    const min_start = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_SCALE, 1, 0, 0.0);
    const min_mid = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_SCALE, 1, 0, 0.5);
    const min_tail = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_SCALE, 1, 0, 0.9);
    const min_end = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_SCALE, 1, 0, 1.0);
    try testing.expectEqual(win, min_start.band[0]);
    try testing.expectEqual(@as(u8, 255), min_start.opacity);
    try testing.expectEqual(@as(u8, 255), min_mid.opacity);
    try testing.expect(min_tail.opacity > 0 and min_tail.opacity < 255);
    try testing.expectEqual(icon, min_end.band[0]);
    try testing.expectEqual(@as(u8, 0), min_end.opacity);

    const cold_start = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_SCALE, 0, 1, 0.0);
    const cold_end = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_SCALE, 0, 1, 1.0);
    try testing.expect(cold_start.opacity >= 190 and cold_start.opacity <= 192);
    try testing.expectEqual(@as(u8, 0), cold_end.opacity);
}

test "dock window motion GENIE pinches lower bands mid-flight and FADE keeps window bounds" {
    const win = c.RECT{ .left = 100, .top = 80, .right = 900, .bottom = 680 };
    const icon = c.RECT{ .left = 476, .top = 980, .right = 524, .bottom = 1028 };

    const genie_mid = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_GENIE, 1, 0, 0.5);
    try testing.expectEqual(@as(c_int, c.AS_DOCK_GENIE_BANDS), genie_mid.count);
    for (0..c.AS_DOCK_GENIE_BANDS - 1) |i| {
        try testing.expectEqual(genie_mid.band[i].bottom, genie_mid.band[i + 1].top);
    }
    const top_w = genie_mid.band[0].right - genie_mid.band[0].left;
    const bot_w = genie_mid.band[c.AS_DOCK_GENIE_BANDS - 1].right - genie_mid.band[c.AS_DOCK_GENIE_BANDS - 1].left;
    try testing.expect(bot_w < top_w);

    const genie_end = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_GENIE, 0, 0, 1.0);
    try testing.expectEqual(win.left, genie_end.band[0].left);
    try testing.expectEqual(win.right, genie_end.band[0].right);
    try testing.expectEqual(win.left, genie_end.band[c.AS_DOCK_GENIE_BANDS - 1].left);
    try testing.expectEqual(win.right, genie_end.band[c.AS_DOCK_GENIE_BANDS - 1].right);

    const fade_open_0 = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_FADE, 0, 0, 0.0);
    const fade_open_1 = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_FADE, 0, 0, 1.0);
    const fade_min_1 = c.as_dock_motion_frame(win, icon, c.AS_DOCK_WINDOW_ANIMATION_FADE, 1, 0, 1.0);
    try testing.expectEqual(@as(c_int, 1), fade_open_0.count);
    try testing.expectEqual(win, fade_open_0.band[0]);
    try testing.expectEqual(@as(u8, 0), fade_open_0.opacity);
    try testing.expectEqual(win, fade_open_1.band[0]);
    try testing.expectEqual(@as(u8, 255), fade_open_1.opacity);
    try testing.expectEqual(win, fade_min_1.band[0]);
    try testing.expectEqual(@as(u8, 0), fade_min_1.opacity);
}

test "dock window GPU mesh GENIE forms smooth S-curve funnel and SCALE/FADE hit exact endpoints" {
    const win = c.RECT{ .left = 100, .top = 80, .right = 900, .bottom = 680 };
    const icon = c.RECT{ .left = 476, .top = 980, .right = 524, .bottom = 1028 };
    const origin = c.RECT{ .left = 100, .top = 80, .right = 900, .bottom = 1028 };

    const g0 = c.as_dock_motion_mesh(win, icon, origin, c.AS_DOCK_WINDOW_ANIMATION_GENIE, 1, 0, 0.0);
    const gmid = c.as_dock_motion_mesh(win, icon, origin, c.AS_DOCK_WINDOW_ANIMATION_GENIE, 1, 0, 0.45);
    const g1 = c.as_dock_motion_mesh(win, icon, origin, c.AS_DOCK_WINDOW_ANIMATION_GENIE, 1, 0, 1.0);
    try testing.expectEqual(@as(c_int, c.AS_DOCK_GENIE_MESH_ROWS + 1), g0.row_count);
    try testing.expectApproxEqAbs(@as(f32, 0.0), g0.rows[0].left, 0.01);
    try testing.expectApproxEqAbs(@as(f32, 800.0), g0.rows[0].right, 0.01);
    try testing.expectApproxEqAbs(@as(f32, 1.0), g0.opacity, 0.001);
    const top_w = gmid.rows[0].right - gmid.rows[0].left;
    const mid_w = gmid.rows[c.AS_DOCK_GENIE_MESH_ROWS / 2].right - gmid.rows[c.AS_DOCK_GENIE_MESH_ROWS / 2].left;
    const bot_w = gmid.rows[c.AS_DOCK_GENIE_MESH_ROWS].right - gmid.rows[c.AS_DOCK_GENIE_MESH_ROWS].left;
    try testing.expect(bot_w < mid_w and mid_w < top_w);
    try testing.expectApproxEqAbs(@as(f32, 376.0), g1.rows[0].left, 0.5);
    try testing.expectApproxEqAbs(@as(f32, 424.0), g1.rows[0].right, 0.5);
    try testing.expectApproxEqAbs(@as(f32, 0.0), g1.opacity, 0.001);

    const s_end = c.as_dock_motion_mesh(win, icon, origin, c.AS_DOCK_WINDOW_ANIMATION_SCALE, 0, 0, 1.0);
    try testing.expectEqual(@as(c_int, 2), s_end.row_count);
    try testing.expectApproxEqAbs(@as(f32, 0.0), s_end.rows[0].left, 0.01);
    try testing.expectApproxEqAbs(@as(f32, 800.0), s_end.rows[0].right, 0.01);
    try testing.expectApproxEqAbs(@as(f32, 1.0), s_end.opacity, 0.001);

    const f_mid = c.as_dock_motion_mesh(win, icon, origin, c.AS_DOCK_WINDOW_ANIMATION_FADE, 1, 0, 0.5);
    try testing.expectEqual(@as(c_int, 2), f_mid.row_count);
    try testing.expect(f_mid.opacity > 0.0 and f_mid.opacity < 1.0);
    try testing.expect((f_mid.rows[0].right - f_mid.rows[0].left) < 800.0);
}

test "dock folder drop guards prevent self-drop, ancestor-drop, and same-parent move while allowing Ctrl copy" {
    try testing.expect(c.as_dock_folder_same_volume(L("C:\\Users\\a.txt"), L("c:\\Docs")) != 0);
    try testing.expect(c.as_dock_folder_same_volume(L("C:\\Users\\a.txt"), L("D:\\Docs")) == 0);
    try testing.expect(c.as_dock_folder_same_volume(L("\\\\srv\\share\\a.txt"), L("\\\\SRV\\SHARE\\sub")) != 0);
    try testing.expect(c.as_dock_folder_same_volume(L("\\\\srv\\share1\\a.txt"), L("\\\\srv\\share2\\b.txt")) == 0);

    try testing.expect(c.as_dock_folder_is_same_or_descendant(L("C:\\Work"), L("C:\\Work")) != 0);
    try testing.expect(c.as_dock_folder_is_same_or_descendant(L("C:\\Work"), L("C:\\Work\\Sub\\Deep")) != 0);
    try testing.expect(c.as_dock_folder_is_same_or_descendant(L("C:\\Work"), L("C:\\Workspace")) == 0);

    try testing.expect(c.as_dock_folder_has_parent(L("C:\\Work\\a.txt"), L("C:\\Work")) != 0);
    try testing.expect(c.as_dock_folder_has_parent(L("C:\\Work\\Sub\\a.txt"), L("C:\\Work")) == 0);

    // Self-drop or dropping a folder into its own descendant is always rejected
    try testing.expect(c.as_dock_folder_can_accept_path(L("C:\\Work"), L("C:\\Work"), 0) == 0);
    try testing.expect(c.as_dock_folder_can_accept_path(L("C:\\Work\\Sub"), L("C:\\Work"), 1) == 0);
    // Moving a file already in dest_dir is rejected, but copying it with Ctrl is allowed
    try testing.expect(c.as_dock_folder_can_accept_path(L("C:\\Work"), L("C:\\Work\\a.txt"), 0) == 0);
    try testing.expect(c.as_dock_folder_can_accept_path(L("C:\\Work"), L("C:\\Work\\a.txt"), 1) != 0);

    const all_eff: c.DWORD = c.DROPEFFECT_COPY | c.DROPEFFECT_MOVE | c.DROPEFFECT_LINK;
    const same_vol = [_][*:0]const u16{L("C:\\Desktop\\report.pdf")};
    const cross_vol = [_][*:0]const u16{L("D:\\Archive\\report.pdf")};
    // Same volume defaults to MOVE; Ctrl forces COPY
    try testing.expectEqual(@as(c.DWORD, c.DROPEFFECT_MOVE), c.as_dock_folder_pick_drop_effect(L("C:\\Docs"), @ptrCast(&same_vol), 1, 0, all_eff));
    try testing.expectEqual(@as(c.DWORD, c.DROPEFFECT_COPY), c.as_dock_folder_pick_drop_effect(L("C:\\Docs"), @ptrCast(&same_vol), 1, c.MK_CONTROL, all_eff));
    // Cross volume defaults to COPY; Shift forces MOVE
    try testing.expectEqual(@as(c.DWORD, c.DROPEFFECT_COPY), c.as_dock_folder_pick_drop_effect(L("C:\\Docs"), @ptrCast(&cross_vol), 1, 0, all_eff));
    try testing.expectEqual(@as(c.DWORD, c.DROPEFFECT_MOVE), c.as_dock_folder_pick_drop_effect(L("C:\\Docs"), @ptrCast(&cross_vol), 1, c.MK_SHIFT, all_eff));

    // Action-specific OLE effect picker allows MOVE for Trash & Folder Move, COPY for Folder Copy, and never MOVE for Pin
    try testing.expectEqual(@as(c.DWORD, c.DROPEFFECT_MOVE), c.as_dock_drop_pick_effect_for_action(c.AS_DOCK_DROP_TRASH, all_eff));
    try testing.expectEqual(@as(c.DWORD, c.DROPEFFECT_MOVE), c.as_dock_drop_pick_effect_for_action(c.AS_DOCK_DROP_FOLDER_MOVE, all_eff));
    try testing.expectEqual(@as(c.DWORD, c.DROPEFFECT_COPY), c.as_dock_drop_pick_effect_for_action(c.AS_DOCK_DROP_FOLDER_COPY, all_eff));
    try testing.expectEqual(@as(c.DWORD, c.DROPEFFECT_LINK), c.as_dock_drop_pick_effect_for_action(c.AS_DOCK_DROP_PIN, all_eff));
    try testing.expectEqual(@as(c.DWORD, c.DROPEFFECT_NONE), c.as_dock_drop_pick_effect_for_action(c.AS_DOCK_DROP_TRASH, c.DROPEFFECT_COPY));
}

test "dock folder classifier, auto colors, monograms, and sorting distinguish folders like macOS" {
    try testing.expectEqual(@as(c_uint, c.AS_FOLDER_GLYPH_DOWNLOADS), c.as_dock_folder_classify(L("C:\\Dummy\\Downloads"), L("Downloads")));
    try testing.expectEqual(@as(c_uint, c.AS_FOLDER_GLYPH_DOCUMENTS), c.as_dock_folder_classify(L("C:\\Dummy\\文档"), L("文档")));
    try testing.expectEqual(@as(c_uint, c.AS_FOLDER_GLYPH_PICTURES), c.as_dock_folder_classify(L("C:\\Dummy\\Photos"), L("Photos")));
    try testing.expectEqual(@as(c_uint, c.AS_FOLDER_GLYPH_MUSIC), c.as_dock_folder_classify(L("C:\\Dummy\\音乐"), L("音乐")));
    try testing.expectEqual(@as(c_uint, c.AS_FOLDER_GLYPH_CODE), c.as_dock_folder_classify(L("C:\\Dummy\\Projects"), L("Projects")));
    try testing.expectEqual(@as(c_uint, c.AS_FOLDER_GLYPH_NONE), c.as_dock_folder_classify(L("C:\\Dummy\\MyAssets"), L("MyAssets")));

    var mono: [4]u16 = undefined;
    c.as_dock_folder_monogram(L("工作资料"), L("C:\\Work"), &mono, mono.len);
    try testing.expectEqualSlices(u16, L("工"), std.mem.sliceTo(&mono, 0));
    c.as_dock_folder_monogram(L("Design Assets"), L("C:\\Design Assets"), &mono, mono.len);
    try testing.expectEqualSlices(u16, L("DA"), std.mem.sliceTo(&mono, 0));
    c.as_dock_folder_monogram(L("macOS"), L("C:\\macOS"), &mono, mono.len);
    try testing.expectEqualSlices(u16, L("MO"), std.mem.sliceTo(&mono, 0));

    // Known folders get classic macOS Blue; distinct custom folders get deterministic styles
    const c_dl = c.as_dock_folder_auto_color(L("C:\\Dummy\\Downloads"), L("Downloads"), c.AS_FOLDER_GLYPH_DOWNLOADS);
    try testing.expectEqual(@as(c_uint, c.AS_FOLDER_COLOR_BLUE), c_dl);
    const c_a = c.as_dock_folder_auto_color(L("C:\\Custom\\Work"), L("Work"), c.AS_FOLDER_GLYPH_NONE);
    const c_a2 = c.as_dock_folder_auto_color(L("c:\\custom\\work\\"), L("Work"), c.AS_FOLDER_GLYPH_NONE);
    try testing.expectEqual(c_a, c_a2);

    // Config JSON round-trip preserves folderDisplay, folderSort, folderColor, folderClick
    const alloc = testing.allocator;
    const cfg = try alloc.create(c.AsConfig);
    defer alloc.destroy(cfg);
    const reparsed = try alloc.create(c.AsConfig);
    defer alloc.destroy(reparsed);
    const sample =
        \\{ "dock": { "pinned": [
        \\  { "id": "folder:work", "name": "Work", "kind": "folder", "target": "C:\\Work", "zone": "files",
        \\    "folderDisplay": "folder", "folderSort": "name", "folderColor": "purple", "folderClick": "open" }
        \\] } }
    ;
    try testing.expect(c.as_config_parse_json(sample.ptr, sample.len, cfg) != 0);
    try testing.expectEqualSlices(u16, L("folder"), std.mem.sliceTo(&cfg.dock.pinned[0].folder_display, 0));
    try testing.expectEqualSlices(u16, L("name"), std.mem.sliceTo(&cfg.dock.pinned[0].folder_sort, 0));
    try testing.expectEqualSlices(u16, L("purple"), std.mem.sliceTo(&cfg.dock.pinned[0].folder_color, 0));
    try testing.expectEqualSlices(u16, L("open"), std.mem.sliceTo(&cfg.dock.pinned[0].folder_click, 0));

    const needed = c.as_config_serialize_json(cfg, null, 0);
    const out = try alloc.alloc(u8, needed + 16);
    defer alloc.free(out);
    const written = c.as_config_serialize_json(cfg, out.ptr, out.len);
    try testing.expect(c.as_config_parse_json(out.ptr, written, reparsed) != 0);
    try testing.expectEqualSlices(u16, L("folder"), std.mem.sliceTo(&reparsed.dock.pinned[0].folder_display, 0));
    try testing.expectEqualSlices(u16, L("name"), std.mem.sliceTo(&reparsed.dock.pinned[0].folder_sort, 0));
    try testing.expectEqualSlices(u16, L("purple"), std.mem.sliceTo(&reparsed.dock.pinned[0].folder_color, 0));
    try testing.expectEqualSlices(u16, L("open"), std.mem.sliceTo(&reparsed.dock.pinned[0].folder_click, 0));

    // Directory listing sorts items cleanly and skips desktop.ini
    const temp = try std.process.getEnvVarOwned(alloc, "TEMP");
    defer alloc.free(temp);
    const root = try std.fmt.allocPrint(alloc, "{s}\\aquashell-folder-sort-{d}", .{ temp, std.time.milliTimestamp() });
    defer alloc.free(root);
    try std.fs.cwd().makePath(root);
    defer std.fs.cwd().deleteTree(root) catch {};
    var dir = try std.fs.cwd().openDir(root, .{});
    defer dir.close();
    try dir.writeFile(.{ .sub_path = "zeta.txt", .data = "z" });
    try dir.writeFile(.{ .sub_path = "alpha.pdf", .data = "a" });
    try dir.writeFile(.{ .sub_path = "desktop.ini", .data = "skip" });
    try dir.makeDir("SubFolder");

    const root_w = try std.unicode.utf8ToUtf16LeAllocZ(alloc, root);
    defer alloc.free(root_w);
    var entries: [8]c.AsFolderChildEntry = undefined;
    var total: c_int = 0;
    const listed = c.as_dock_folder_list_items(root_w, c.AS_FOLDER_SORT_NAME, &entries, 8, &total);
    try testing.expectEqual(@as(c_int, 3), listed);
    try testing.expectEqual(@as(c_int, 3), total);
    try testing.expectEqualSlices(u16, L("alpha.pdf"), std.mem.sliceTo(&entries[0].name, 0));
    try testing.expectEqualSlices(u16, L("SubFolder"), std.mem.sliceTo(&entries[1].name, 0));
    try testing.expectEqualSlices(u16, L("zeta.txt"), std.mem.sliceTo(&entries[2].name, 0));

    const by_kind = c.as_dock_folder_list_items(root_w, c.AS_FOLDER_SORT_KIND, &entries, 8, &total);
    try testing.expectEqual(@as(c_int, 3), by_kind);
    try testing.expect(entries[0].is_dir != 0);
    try testing.expectEqualSlices(u16, L("SubFolder"), std.mem.sliceTo(&entries[0].name, 0));
}

test "pin candidate filesystem path accepts real files, folders, shortcuts, and excludes virtual items and URLs" {
    var cand = std.mem.zeroes(c.AsPinCandidate);
    setWide(&cand.pin.kind, "document");
    setWide(&cand.pin.target, "C:\\Users\\test\\doc.pdf");
    try testing.expect(c.as_pin_candidate_filesystem_path(&cand) != null);

    setWide(&cand.pin.kind, "lnk");
    setWide(&cand.pin.target, "C:\\Users\\test\\Desktop\\App.lnk");
    try testing.expect(c.as_pin_candidate_filesystem_path(&cand) != null);

    setWide(&cand.pin.kind, "url");
    setWide(&cand.pin.target, "https://example.com");
    try testing.expect(c.as_pin_candidate_filesystem_path(&cand) == null);

    setWide(&cand.pin.kind, "shellitem");
    setWide(&cand.pin.target, "::{20D04FE0-3AEA-1069-A2D8-08002B30309D}");
    try testing.expect(c.as_pin_candidate_filesystem_path(&cand) == null);

    setWide(&cand.pin.kind, "aumid");
    setWide(&cand.pin.target, "shell:AppsFolder\\Microsoft.WindowsCalculator_8wekyb3d8bbwe!App");
    try testing.expect(c.as_pin_candidate_filesystem_path(&cand) == null);
}