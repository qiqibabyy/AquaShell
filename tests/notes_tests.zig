const std = @import("std");
const testing = std.testing;
const support = @import("test_support.zig");
const c = support.c;
const L = support.L;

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
