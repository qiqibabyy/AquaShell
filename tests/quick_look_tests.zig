const std = @import("std");
const testing = std.testing;
const support = @import("test_support.zig");
const c = support.c;
const L = support.L;

test "quick look path classification covers media, fonts, docs, code and extensionless text" {
    try testing.expectEqual(@as(c_int, c.AS_QL_IMAGE), @as(c_int, @intCast(c.as_ql_classify_path(L("C:\\a\\photo.PNG")))));
    try testing.expectEqual(@as(c_int, c.AS_QL_IMAGE), @as(c_int, @intCast(c.as_ql_classify_path(L("C:\\a\\anim.gif")))));
    try testing.expectEqual(@as(c_int, c.AS_QL_AUDIO), @as(c_int, @intCast(c.as_ql_classify_path(L("C:\\a\\song.mp3")))));
    try testing.expectEqual(@as(c_int, c.AS_QL_AUDIO), @as(c_int, @intCast(c.as_ql_classify_path(L("C:\\a\\track.flac")))));
    try testing.expectEqual(@as(c_int, c.AS_QL_VIDEO), @as(c_int, @intCast(c.as_ql_classify_path(L("C:\\a\\clip.mp4")))));
    try testing.expectEqual(@as(c_int, c.AS_QL_VIDEO), @as(c_int, @intCast(c.as_ql_classify_path(L("C:\\a\\movie.mkv")))));
    try testing.expectEqual(@as(c_int, c.AS_QL_FONT), @as(c_int, @intCast(c.as_ql_classify_path(L("C:\\a\\Inter.ttf")))));
    try testing.expectEqual(@as(c_int, c.AS_QL_FONT), @as(c_int, @intCast(c.as_ql_classify_path(L("C:\\a\\PingFang.ttc")))));
    try testing.expectEqual(@as(c_int, c.AS_QL_PDF), @as(c_int, @intCast(c.as_ql_classify_path(L("C:\\a\\doc.pdf")))));
    try testing.expectEqual(@as(c_int, c.AS_QL_ARCHIVE), @as(c_int, @intCast(c.as_ql_classify_path(L("C:\\a\\pkg.zip")))));
    try testing.expectEqual(@as(c_int, c.AS_QL_TEXT), @as(c_int, @intCast(c.as_ql_classify_path(L("C:\\a\\README")))));
    try testing.expectEqual(@as(c_int, c.AS_QL_TEXT), @as(c_int, @intCast(c.as_ql_classify_path(L("C:\\a\\LICENSE")))));
    try testing.expectEqual(@as(c_int, c.AS_QL_INFO), @as(c_int, @intCast(c.as_ql_classify_path(L("C:\\a\\app.exe")))));

    var lang: c.AsQlCodeLang = c.AS_QL_LANG_NONE;
    var delim: u16 = 0;
    try testing.expectEqual(@as(c_int, c.AS_QL_TEXT_MARKDOWN), @as(c_int, @intCast(c.as_ql_detect_text_view(L("note.md"), &lang, &delim))));
    try testing.expectEqual(@as(c_int, c.AS_QL_TEXT_TABLE), @as(c_int, @intCast(c.as_ql_detect_text_view(L("data.csv"), &lang, &delim))));
    try testing.expectEqual(@as(u16, ','), delim);
    try testing.expectEqual(@as(c_int, c.AS_QL_TEXT_TABLE), @as(c_int, @intCast(c.as_ql_detect_text_view(L("data.tsv"), &lang, &delim))));
    try testing.expectEqual(@as(u16, '\t'), delim);
    try testing.expectEqual(@as(c_int, c.AS_QL_TEXT_CODE), @as(c_int, @intCast(c.as_ql_detect_text_view(L("build.zig"), &lang, &delim))));
    try testing.expectEqual(@as(c_int, c.AS_QL_LANG_ZIG), @as(c_int, @intCast(lang)));
}

test "quick look tokenizer highlights C, JSON, Zig and multiline block comments" {
    var tokens: [32]c.AsQlToken = undefined;
    var in_block: c.BOOL = 0;

    const c_line = L("static int n = 42; /* start");
    const n1 = c.as_ql_tokenize_line(c_line.ptr, c_line.len, c.AS_QL_LANG_C, &in_block, &tokens, tokens.len);
    try testing.expect(n1 >= 5);
    try testing.expect(in_block != 0);
    try testing.expectEqual(@as(u8, c.AS_QL_TOK_KEYWORD), tokens[0].kind);
    try testing.expectEqual(@as(u8, c.AS_QL_TOK_TYPE), tokens[2].kind);

    const c_line2 = L("continued */ return 0;");
    const n2 = c.as_ql_tokenize_line(c_line2.ptr, c_line2.len, c.AS_QL_LANG_C, &in_block, &tokens, tokens.len);
    try testing.expect(n2 >= 3);
    try testing.expect(in_block == 0);
    try testing.expectEqual(@as(u8, c.AS_QL_TOK_COMMENT), tokens[0].kind);

    const json_line = L("  \"name\": \"AquaShell\", \"ok\": true");
    in_block = 0;
    const nj = c.as_ql_tokenize_line(json_line.ptr, json_line.len, c.AS_QL_LANG_JSON, &in_block, &tokens, tokens.len);
    var saw_key = false;
    var saw_str = false;
    var saw_kw = false;
    for (tokens[0..@intCast(nj)]) |t| {
        if (t.kind == c.AS_QL_TOK_KEY) saw_key = true;
        if (t.kind == c.AS_QL_TOK_STRING) saw_str = true;
        if (t.kind == c.AS_QL_TOK_KEYWORD) saw_kw = true;
    }
    try testing.expect(saw_key and saw_str and saw_kw);
}

test "quick look markdown and CSV parsers handle headings, fences and quoted cells" {
    var in_fence: c.BOOL = 0;
    var md: c.AsQlMdLine = undefined;

    const h1 = L("# **标题** 与 [链接](https://example.com)");
    c.as_ql_parse_markdown_line(h1.ptr, h1.len, &in_fence, &md);
    try testing.expectEqual(@as(c_int, c.AS_QL_MD_H1), @as(c_int, @intCast(md.kind)));
    try testing.expectEqualSlices(u16, L("标题 与 链接"), std.mem.sliceTo(&md.text, 0));

    const fence = L("```zig");
    c.as_ql_parse_markdown_line(fence.ptr, fence.len, &in_fence, &md);
    try testing.expect(in_fence != 0);
    const body = L("const x = 1;");
    c.as_ql_parse_markdown_line(body.ptr, body.len, &in_fence, &md);
    try testing.expectEqual(@as(c_int, c.AS_QL_MD_CODE), @as(c_int, @intCast(md.kind)));
    const fence_end = L("```");
    c.as_ql_parse_markdown_line(fence_end.ptr, fence_end.len, &in_fence, &md);
    try testing.expect(in_fence == 0);

    var scratch: [256]u16 = undefined;
    var cells: [8][*c]const u16 = undefined;
    const csv = L("苹果,\"带,逗号\",\"引\"\"号\",100");
    const col_n = c.as_ql_parse_table_row(csv.ptr, csv.len, ',', &scratch, scratch.len, &cells, cells.len);
    try testing.expectEqual(@as(c_int, 4), col_n);
    try testing.expectEqualSlices(u16, L("苹果"), std.mem.span(@as([*:0]const u16, @ptrCast(cells[0]))));
    try testing.expectEqualSlices(u16, L("带,逗号"), std.mem.span(@as([*:0]const u16, @ptrCast(cells[1]))));
    try testing.expectEqualSlices(u16, L("引\"号"), std.mem.span(@as([*:0]const u16, @ptrCast(cells[2]))));
    try testing.expectEqualSlices(u16, L("100"), std.mem.span(@as([*:0]const u16, @ptrCast(cells[3]))));
}

test "quick look adaptive window sizing adapts to info cards, audio, landscape and portrait images" {
    const work = c.RECT{ .left = 0, .top = 0, .right = 1920, .bottom = 1040 };
    const info_sz = c.as_ql_compute_ideal_window_size(c.AS_QL_INFO, 0, 0, work, 96);
    const audio_sz = c.as_ql_compute_ideal_window_size(c.AS_QL_AUDIO, 0, 0, work, 96);
    const wide_sz = c.as_ql_compute_ideal_window_size(c.AS_QL_IMAGE, 1600, 600, work, 96);
    const tall_sz = c.as_ql_compute_ideal_window_size(c.AS_QL_IMAGE, 600, 1600, work, 96);

    try testing.expect(info_sz.cx < 650 and info_sz.cy < 400);
    try testing.expect(audio_sz.cx < 650 and audio_sz.cy < 450);
    try testing.expect(wide_sz.cx > wide_sz.cy);
    try testing.expect(tall_sz.cy > tall_sz.cx);
    try testing.expect(wide_sz.cx <= 1920 and tall_sz.cy <= 1040);
}

test "quick look font name table extractor parses UTF-16BE SFNT family and rejects corrupt input" {
    // 构造最小合法 TrueType SFNT + name 表（Platform 3, Encoding 1, NameID 1 = "AquaSans"）
    const name_str = "AquaSans";
    var buf: [128]u8 = [_]u8{0} ** 128;
    // SFNT header: 0x00010000, numTables=1
    buf[0] = 0x00; buf[1] = 0x01; buf[2] = 0x00; buf[3] = 0x00;
    buf[4] = 0x00; buf[5] = 0x01;
    // Table record at offset 12: 'name', offset=32, length=34
    buf[12] = 'n'; buf[13] = 'a'; buf[14] = 'm'; buf[15] = 'e';
    buf[20] = 0; buf[21] = 0; buf[22] = 0; buf[23] = 32;
    buf[24] = 0; buf[25] = 0; buf[26] = 0; buf[27] = 34;
    // name table header at 32: format=0, count=1, stringOffset=18
    buf[34] = 0; buf[35] = 1;
    buf[36] = 0; buf[37] = 18;
    // name record at 38: platform=3, encoding=1, lang=0x0409, nameID=1, len=16, offset=0
    buf[38] = 0; buf[39] = 3;
    buf[40] = 0; buf[41] = 1;
    buf[42] = 0x04; buf[43] = 0x09;
    buf[44] = 0; buf[45] = 1;
    buf[46] = 0; buf[47] = name_str.len * 2;
    buf[48] = 0; buf[49] = 0;
    // UTF-16BE bytes at 32 + 18 = 50
    for (name_str, 0..) |ch, idx| {
        buf[50 + idx * 2] = 0;
        buf[50 + idx * 2 + 1] = ch;
    }

    var family: [64]u16 = undefined;
    try testing.expect(c.as_ql_extract_font_family(&buf, buf.len, &family, family.len) != 0);
    try testing.expectEqualSlices(u16, L("AquaSans"), std.mem.sliceTo(&family, 0));

    const garbage = [_]u8{ 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    try testing.expect(c.as_ql_extract_font_family(&garbage, garbage.len, &family, family.len) == 0);
}

test "quick look decodes CSV table and reads stored ZIP entry in memory without disk extraction" {
    var tmp_dir = testing.tmpDir(.{});
    defer tmp_dir.cleanup();

    // 1. 测试 CSV 解码标记 is_table
    try tmp_dir.dir.writeFile(.{ .sub_path = "report.csv", .data = "列1,列2\r\n甲,100\r\n" });
    const csv_abs = try tmp_dir.dir.realpathAlloc(testing.allocator, "report.csv");
    defer testing.allocator.free(csv_abs);
    const csv_w = try std.unicode.utf8ToUtf16LeAllocZ(testing.allocator, csv_abs);
    defer testing.allocator.free(csv_w);

    var content = std.mem.zeroes(c.as_ql_content);
    try testing.expect(c.as_ql_decode(csv_w.ptr, 800, 600, 0, &content) != 0);
    defer c.as_ql_content_free(&content);
    try testing.expectEqual(@as(c_int, c.AS_QL_TEXT), @as(c_int, @intCast(content.kind)));
    try testing.expect(content.is_table != 0);
    try testing.expectEqual(@as(u16, ','), content.table_delimiter);

    // 2. 构造最小有效无压缩 ZIP（含 hello.txt），验证目录预览与包内条目直接内存解码
    const entry_name = "hello.txt";
    const entry_body = "Hello QuickLook ZIP!";
    const crc = std.hash.Crc32.hash(entry_body);
    var zip_bytes = std.ArrayList(u8).empty;
    defer zip_bytes.deinit(testing.allocator);

    // Local File Header (30 + name + body)
    try zip_bytes.appendSlice(testing.allocator, &[_]u8{ 0x50, 0x4b, 0x03, 0x04, 20, 0, 0, 0, 0, 0, 0, 0, 0, 0 });
    try zip_bytes.appendSlice(testing.allocator, std.mem.asBytes(&std.mem.nativeToLittle(u32, crc)));
    try zip_bytes.appendSlice(testing.allocator, std.mem.asBytes(&std.mem.nativeToLittle(u32, entry_body.len)));
    try zip_bytes.appendSlice(testing.allocator, std.mem.asBytes(&std.mem.nativeToLittle(u32, entry_body.len)));
    try zip_bytes.appendSlice(testing.allocator, std.mem.asBytes(&std.mem.nativeToLittle(u16, entry_name.len)));
    try zip_bytes.appendSlice(testing.allocator, &[_]u8{ 0, 0 });
    try zip_bytes.appendSlice(testing.allocator, entry_name);
    try zip_bytes.appendSlice(testing.allocator, entry_body);

    const cd_offset: u32 = @intCast(zip_bytes.items.len);
    // Central Directory Header (46 + name)
    try zip_bytes.appendSlice(testing.allocator, &[_]u8{ 0x50, 0x4b, 0x01, 0x02, 20, 0, 20, 0, 0, 0, 0, 0, 0, 0, 0, 0 });
    try zip_bytes.appendSlice(testing.allocator, std.mem.asBytes(&std.mem.nativeToLittle(u32, crc)));
    try zip_bytes.appendSlice(testing.allocator, std.mem.asBytes(&std.mem.nativeToLittle(u32, entry_body.len)));
    try zip_bytes.appendSlice(testing.allocator, std.mem.asBytes(&std.mem.nativeToLittle(u32, entry_body.len)));
    try zip_bytes.appendSlice(testing.allocator, std.mem.asBytes(&std.mem.nativeToLittle(u16, entry_name.len)));
    try zip_bytes.appendSlice(testing.allocator, &[_]u8{ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 });
    try zip_bytes.appendSlice(testing.allocator, entry_name);
    const cd_size: u32 = @intCast(zip_bytes.items.len - cd_offset);

    // End of Central Directory (22 bytes)
    try zip_bytes.appendSlice(testing.allocator, &[_]u8{ 0x50, 0x4b, 0x05, 0x06, 0, 0, 0, 0, 1, 0, 1, 0 });
    try zip_bytes.appendSlice(testing.allocator, std.mem.asBytes(&std.mem.nativeToLittle(u32, cd_size)));
    try zip_bytes.appendSlice(testing.allocator, std.mem.asBytes(&std.mem.nativeToLittle(u32, cd_offset)));
    try zip_bytes.appendSlice(testing.allocator, &[_]u8{ 0, 0 });

    try tmp_dir.dir.writeFile(.{ .sub_path = "sample.zip", .data = zip_bytes.items });
    const zip_abs = try tmp_dir.dir.realpathAlloc(testing.allocator, "sample.zip");
    defer testing.allocator.free(zip_abs);
    const zip_w = try std.unicode.utf8ToUtf16LeAllocZ(testing.allocator, zip_abs);
    defer testing.allocator.free(zip_w);

    var zip_content = std.mem.zeroes(c.as_ql_content);
    try testing.expect(c.as_ql_decode(zip_w.ptr, 800, 600, 0, &zip_content) != 0);
    defer c.as_ql_content_free(&zip_content);
    try testing.expectEqual(@as(c_int, c.AS_QL_ARCHIVE), @as(c_int, @intCast(zip_content.kind)));
    try testing.expectEqual(@as(c_uint, 1), zip_content.item_count);
    try testing.expect(zip_content.items[0].can_preview != 0);

    var inner = std.mem.zeroes(c.as_ql_content);
    try testing.expect(c.as_ql_decode_zip_entry(zip_w.ptr, L("hello.txt"), 800, 600, &inner) != 0);
    defer c.as_ql_content_free(&inner);
    try testing.expectEqual(@as(c_int, c.AS_QL_TEXT), @as(c_int, @intCast(inner.kind)));
    try testing.expect(inner.text != null);
    try testing.expectEqualSlices(u16, L("Hello QuickLook ZIP!"), std.mem.span(@as([*:0]const u16, @ptrCast(inner.text))));
}

test "quick look decodes RTF, RTF/HTML disguised .doc and 0-byte .docx gracefully" {
    var tmp_dir = testing.tmpDir(.{});
    defer tmp_dir.cleanup();

    // 1. 0 字节新建 .docx 不应崩溃，应提示空白文档
    try tmp_dir.dir.writeFile(.{ .sub_path = "blank.docx", .data = "" });
    const blank_abs = try tmp_dir.dir.realpathAlloc(testing.allocator, "blank.docx");
    defer testing.allocator.free(blank_abs);
    const blank_w = try std.unicode.utf8ToUtf16LeAllocZ(testing.allocator, blank_abs);
    defer testing.allocator.free(blank_w);

    var blank_c = std.mem.zeroes(c.as_ql_content);
    try testing.expect(c.as_ql_decode(blank_w.ptr, 800, 600, 0, &blank_c) != 0);
    defer c.as_ql_content_free(&blank_c);
    try testing.expect(blank_c.message != null);
    try testing.expectEqualSlices(u16, L("此文档为空白文档"), std.mem.span(@as([*:0]const u16, @ptrCast(blank_c.message))));

    // 2. RTF 格式（含中文 \uN Unicode 转义）
    const rtf_sample = "{\\rtf1\\ansi\\uc1{\\fonttbl{\\f0 SimSun;}}Hello \\u23454?\\u39564?\\par Second line}";
    try tmp_dir.dir.writeFile(.{ .sub_path = "note.rtf", .data = rtf_sample });
    const rtf_abs = try tmp_dir.dir.realpathAlloc(testing.allocator, "note.rtf");
    defer testing.allocator.free(rtf_abs);
    const rtf_w = try std.unicode.utf8ToUtf16LeAllocZ(testing.allocator, rtf_abs);
    defer testing.allocator.free(rtf_w);

    var rtf_c = std.mem.zeroes(c.as_ql_content);
    try testing.expect(c.as_ql_decode(rtf_w.ptr, 800, 600, 0, &rtf_c) != 0);
    defer c.as_ql_content_free(&rtf_c);
    try testing.expectEqual(@as(c_int, c.AS_QL_TEXT), @as(c_int, @intCast(rtf_c.kind)));
    try testing.expect(rtf_c.text != null);
    try testing.expect(std.mem.indexOf(u16, std.mem.span(@as([*:0]const u16, @ptrCast(rtf_c.text))), L("Hello 实验")) != null);

    // 3. HTML 伪装的 .doc 文档
    const html_doc = "<html><head><style>body{color:red}</style></head><body><p>实验报告正文</p><p>第二段</p></body></html>";
    try tmp_dir.dir.writeFile(.{ .sub_path = "export.doc", .data = html_doc });
    const hdoc_abs = try tmp_dir.dir.realpathAlloc(testing.allocator, "export.doc");
    defer testing.allocator.free(hdoc_abs);
    const hdoc_w = try std.unicode.utf8ToUtf16LeAllocZ(testing.allocator, hdoc_abs);
    defer testing.allocator.free(hdoc_w);

    var hdoc_c = std.mem.zeroes(c.as_ql_content);
    try testing.expect(c.as_ql_decode(hdoc_w.ptr, 800, 600, 0, &hdoc_c) != 0);
    defer c.as_ql_content_free(&hdoc_c);
    try testing.expectEqual(@as(c_int, c.AS_QL_TEXT), @as(c_int, @intCast(hdoc_c.kind)));
    try testing.expect(hdoc_c.prefer_shell_preview != 0);
    try testing.expect(hdoc_c.text != null);
    try testing.expect(std.mem.indexOf(u16, std.mem.span(@as([*:0]const u16, @ptrCast(hdoc_c.text))), L("实验报告正文")) != null);
}
