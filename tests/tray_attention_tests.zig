const std = @import("std");
const testing = std.testing;
const support = @import("test_support.zig");
const c = support.c;
const L = support.L;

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

test "tray import learns Explorer's record signature from a known icon and extracts records" {
    const prefix: usize = c.AS_TRAY_IMPORT_PREFIX;
    const rec_len: usize = c.AS_TRAY_IMPORT_RECORD;
    var buf = [_]u8{0} ** 2048;
    const sig = [3]u64{ 0x7FFFFD6D9770, 0x7FFFFD6D9738, 0x7FFFFD6D9650 };

    const Rec = struct { hwnd: u64, uid: u32, ver: u32, cb: u32, view: u64, icon: u64, guid_byte: u8 };
    const recs = [_]Rec{
        .{ .hwnd = 0x1021E, .uid = 1, .ver = 0, .cb = 0x8000, .view = 0x5A873460, .icon = 0x60545, .guid_byte = 0 },
        .{ .hwnd = 0x20478, .uid = 1051, .ver = 3, .cb = 0xB00, .view = 0x5A6C4460, .icon = 0x80447, .guid_byte = 0 },
        .{ .hwnd = 0x1049A, .uid = 0, .ver = 4, .cb = 0xB86, .view = 0, .icon = 0x104A6, .guid_byte = 0xD3 },
    };
    // Records at 8-aligned offsets 64, 512 and 1024; a decoy hwnd match without a signature at 1536.
    const offs = [_]usize{ 64, 512, 1024 };
    for (recs, offs) |r, at| {
        for (sig, 0..) |s, k| std.mem.writeInt(u64, buf[at + k * 8 ..][0..8], s, .little);
        const o = at + prefix;
        std.mem.writeInt(u64, buf[o..][0..8], r.hwnd, .little);
        std.mem.writeInt(u32, buf[o + c.AS_TRAY_IMPORT_OFF_UID ..][0..4], r.uid, .little);
        buf[o + c.AS_TRAY_IMPORT_OFF_GUID] = r.guid_byte;
        std.mem.writeInt(u32, buf[o + c.AS_TRAY_IMPORT_OFF_VERSION ..][0..4], r.ver, .little);
        std.mem.writeInt(u32, buf[o + c.AS_TRAY_IMPORT_OFF_CALLBACK ..][0..4], r.cb, .little);
        std.mem.writeInt(u64, buf[o + c.AS_TRAY_IMPORT_OFF_VIEW ..][0..8], r.view, .little);
        std.mem.writeInt(u64, buf[o + c.AS_TRAY_IMPORT_OFF_ICON ..][0..8], r.icon, .little);
    }
    std.mem.writeInt(u64, buf[1536 + prefix ..][0..8], 0x1021E, .little);
    try testing.expect(1536 + prefix + rec_len <= buf.len);

    // Wrong callback message: the record is not accepted as the anchor
    var anchor = std.mem.zeroes(c.AsTrayImportAnchor);
    anchor.hwnd = 0x1021E;
    anchor.uid = 1;
    anchor.version = 0;
    anchor.callback = 0x8001;
    var learned = std.mem.zeroes(c.AsTrayImportSig);
    try testing.expectEqual(@as(c.BOOL, 0), c.as_tray_import_learn(&buf, buf.len, &anchor, 1, &learned));

    anchor.callback = 0x8000;
    try testing.expect(c.as_tray_import_learn(&buf, buf.len, &anchor, 1, &learned) != 0);
    try testing.expectEqual(sig[0], learned.v[0]);
    try testing.expectEqual(sig[2], learned.v[2]);

    var out: [8]c.AsTrayImportRecord = undefined;
    const n = c.as_tray_import_extract(&buf, buf.len, &learned, &out, 0, out.len);
    try testing.expectEqual(@as(c_int, 3), n);
    try testing.expectEqual(@as(u64, 0x20478), out[1].hwnd);
    try testing.expectEqual(@as(c_uint, 1051), out[1].uid);
    try testing.expectEqual(@as(c_uint, 3), out[1].version);
    try testing.expectEqual(@as(c_uint, 0xB00), out[1].callback);
    try testing.expectEqual(@as(u64, 0x80447), out[1].icon);
    try testing.expect(out[1].shown != 0 and out[1].has_guid == 0);
    try testing.expect(out[2].shown == 0 and out[2].has_guid != 0);

    // Capacity is respected
    try testing.expectEqual(@as(c_int, 2), c.as_tray_import_extract(&buf, buf.len, &learned, &out, 0, 2));
}

test "tray import resolves Explorer's known-folder exe paths" {
    var out: [260]u16 = std.mem.zeroes([260]u16);
    c.as_tray_import_resolve_path(L("{6D809377-6AF0-444B-8957-A3773F02200E}\\NVIDIA Corporation\\NvContainer\\nvcontainer.exe"), &out, out.len);
    const got = std.mem.sliceTo(&out, 0);
    try testing.expect(got.len > 0 and got[0] != '{');
    try testing.expect(std.mem.endsWith(u16, got, L("\\NVIDIA Corporation\\NvContainer\\nvcontainer.exe")));

    c.as_tray_import_resolve_path(L("D:\\Mem Reduct\\memreduct.exe"), &out, out.len);
    try testing.expectEqualSlices(u16, L("D:\\Mem Reduct\\memreduct.exe"), std.mem.sliceTo(&out, 0));

    // Unknown folder id is kept as text
    c.as_tray_import_resolve_path(L("{00000000-0000-0000-0000-000000000000}\\x.exe"), &out, out.len);
    try testing.expectEqualSlices(u16, L("{00000000-0000-0000-0000-000000000000}\\x.exe"), std.mem.sliceTo(&out, 0));
}
