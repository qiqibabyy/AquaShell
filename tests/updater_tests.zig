const std = @import("std");
const testing = std.testing;
const support = @import("test_support.zig");
const c = support.c;
const L = support.L;

test "updater parses and compares semantic versions" {
    var parts: [3]c_int = undefined;
    try testing.expect(c.as_updater_parse_version("v1.2.3", &parts) != 0);
    try testing.expectEqual(@as(c_int, 1), parts[0]);
    try testing.expectEqual(@as(c_int, 2), parts[1]);
    try testing.expectEqual(@as(c_int, 3), parts[2]);

    try testing.expect(c.as_updater_compare_version("0.1.0", "0.2.0") < 0);
    try testing.expect(c.as_updater_compare_version("v0.1.9", "0.1.10") < 0);
    try testing.expect(c.as_updater_compare_version("v1.0.0", "1.0.0") == 0);
    try testing.expect(c.as_updater_compare_version("1.2.0", "1.1.9") > 0);
    try testing.expect(c.as_updater_parse_version("not-a-ver", &parts) == 0);
}

test "updater parses GitHub release JSON preferring Setup.exe over portable ZIP" {
    const sample =
        \\{
        \\  "tag_name": "v0.2.0",
        \\  "name": "AquaShell v0.2.0",
        \\  "html_url": "https://github.com/qiqibabyy/AquaShell/releases/tag/v0.2.0",
        \\  "body": "新增一键安装与实时自动更新\\n修复若干问题",
        \\  "assets": [
        \\    {
        \\      "name": "AquaShell-v0.2.0-win64-portable.zip",
        \\      "browser_download_url": "https://github.com/qiqibabyy/AquaShell/releases/download/v0.2.0/AquaShell-v0.2.0-win64-portable.zip"
        \\    },
        \\    {
        \\      "name": "AquaShell-Setup-v0.2.0-win64.exe",
        \\      "browser_download_url": "https://github.com/qiqibabyy/AquaShell/releases/download/v0.2.0/AquaShell-Setup-v0.2.0-win64.exe"
        \\    },
        \\    {
        \\      "name": "AquaShell-Setup-v0.2.0-win64.exe.sha256",
        \\      "browser_download_url": "https://github.com/qiqibabyy/AquaShell/releases/download/v0.2.0/AquaShell-Setup-v0.2.0-win64.exe.sha256"
        \\    }
        \\  ]
        \\}
    ;

    var info = std.mem.zeroes(c.AsUpdateInfo);
    try testing.expect(c.as_updater_parse_github_release(sample.ptr, sample.len, "0.1.0", &info) != 0);
    try testing.expect(info.has_update != 0);
    try testing.expectEqual(@as(c_uint, c.AS_UPD_AVAILABLE), info.state);
    try testing.expect(info.asset_is_setup != 0);
    try testing.expectEqualSlices(u16, L("0.2.0"), std.mem.sliceTo(&info.latest_version, 0));
    try testing.expectEqualSlices(u16, L("AquaShell-Setup-v0.2.0-win64.exe"), std.mem.sliceTo(&info.asset_name, 0));
    try testing.expect(std.mem.indexOf(u16, std.mem.sliceTo(&info.sha256_url, 0), L(".exe.sha256")) != null);

    var same = std.mem.zeroes(c.AsUpdateInfo);
    try testing.expect(c.as_updater_parse_github_release(sample.ptr, sample.len, "0.2.0", &same) != 0);
    try testing.expect(same.has_update == 0);
    try testing.expectEqual(@as(c_uint, c.AS_UPD_UP_TO_DATE), same.state);
}

test "updater computes and validates file SHA-256" {
    var tmp_dir = testing.tmpDir(.{});
    defer tmp_dir.cleanup();
    try tmp_dir.dir.writeFile(.{ .sub_path = "payload.bin", .data = "abc" });
    const abs = try tmp_dir.dir.realpathAlloc(testing.allocator, "payload.bin");
    defer testing.allocator.free(abs);
    const wpath = try std.unicode.utf8ToUtf16LeAllocZ(testing.allocator, abs);
    defer testing.allocator.free(wpath);

    var hex: [65]u8 = undefined;
    try testing.expect(c.as_updater_file_sha256(wpath.ptr, &hex) != 0);
    try testing.expectEqualStrings("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", std.mem.sliceTo(&hex, 0));

    var parsed: [65]u8 = undefined;
    const sha_line = "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD  payload.bin\n";
    try testing.expect(c.as_updater_parse_sha256_text(sha_line.ptr, sha_line.len, &parsed) != 0);
    try testing.expectEqualStrings(std.mem.sliceTo(&hex, 0), std.mem.sliceTo(&parsed, 0));
}
