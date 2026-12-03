const std = @import("std");
const testing = std.testing;
const support = @import("test_support.zig");
const c = support.c;
const L = support.L;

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

test "dock position supports bottom, left, right, avoidDesktopIcons, and computes vertical window depth" {
    try testing.expectEqual(@as(c_uint, c.AS_DOCK_POS_BOTTOM), c.as_dock_position_from_name("bottom"));
    try testing.expectEqual(@as(c_uint, c.AS_DOCK_POS_LEFT), c.as_dock_position_from_name("left"));
    try testing.expectEqual(@as(c_uint, c.AS_DOCK_POS_LEFT), c.as_dock_position_from_name("LEFT"));
    try testing.expectEqual(@as(c_uint, c.AS_DOCK_POS_RIGHT), c.as_dock_position_from_name("right"));
    try testing.expectEqual(@as(c_uint, c.AS_DOCK_POS_RIGHT), c.as_dock_position_from_name("Right"));
    try testing.expectEqual(@as(c_uint, c.AS_DOCK_POS_BOTTOM), c.as_dock_position_from_name("top"));
    try testing.expectEqual(@as(c_uint, c.AS_DOCK_POS_BOTTOM), c.as_dock_position_from_name(null));
    try testing.expectEqualStrings("bottom", std.mem.sliceTo(c.as_dock_position_name(c.AS_DOCK_POS_BOTTOM), 0));
    try testing.expectEqualStrings("left", std.mem.sliceTo(c.as_dock_position_name(c.AS_DOCK_POS_LEFT), 0));
    try testing.expectEqualStrings("right", std.mem.sliceTo(c.as_dock_position_name(c.AS_DOCK_POS_RIGHT), 0));

    var m: c.AsDockMetrics = undefined;
    c.as_dock_metrics(48, c.AS_DOCK_PADDING_STANDARD, 1.8, &m);
    try testing.expectEqual(m.window_h, c.as_dock_window_depth(48, c.AS_DOCK_PADDING_STANDARD, 1.8, c.AS_DOCK_POS_BOTTOM));
    const left_d = c.as_dock_window_depth(48, c.AS_DOCK_PADDING_STANDARD, 1.8, c.AS_DOCK_POS_LEFT);
    const right_d = c.as_dock_window_depth(48, c.AS_DOCK_PADDING_STANDARD, 1.8, c.AS_DOCK_POS_RIGHT);
    try testing.expect(left_d > m.window_h and left_d == right_d);

    const cfg = try testing.allocator.create(c.AsConfig);
    defer testing.allocator.destroy(cfg);
    const reparsed = try testing.allocator.create(c.AsConfig);
    defer testing.allocator.destroy(reparsed);

    c.as_config_init_defaults(cfg);
    try testing.expect(cfg.dock.avoid_desktop_icons != 0);
    try testing.expectEqual(@as(c.BOOL, 0), cfg.dock.auto_arrange_new_icons_right);

    const right_json =
        \\{ "dock": { "position": "RIGHT", "avoidDesktopIcons": false, "autoArrangeNewIconsRight": true } }
    ;
    try testing.expect(c.as_config_parse_json(right_json.ptr, right_json.len, cfg) != 0);
    try testing.expectEqualStrings("right", std.mem.sliceTo(&cfg.dock.position, 0));
    try testing.expectEqual(@as(c.BOOL, 0), cfg.dock.avoid_desktop_icons);
    try testing.expect(cfg.dock.auto_arrange_new_icons_right != 0);

    const n = c.as_config_serialize_json(cfg, null, 0);
    const buf = try testing.allocator.alloc(u8, n + 1);
    defer testing.allocator.free(buf);
    try testing.expectEqual(n, c.as_config_serialize_json(cfg, buf.ptr, buf.len));
    try testing.expect(std.mem.indexOf(u8, buf[0..n], "\"position\": \"right\"") != null);
    try testing.expect(std.mem.indexOf(u8, buf[0..n], "\"avoidDesktopIcons\": false") != null);
    try testing.expect(std.mem.indexOf(u8, buf[0..n], "\"autoArrangeNewIconsRight\": true") != null);
    try testing.expect(c.as_config_parse_json(buf.ptr, n, reparsed) != 0);
    try testing.expectEqualStrings("right", std.mem.sliceTo(&reparsed.dock.position, 0));
    try testing.expectEqual(@as(c.BOOL, 0), reparsed.dock.avoid_desktop_icons);
    try testing.expect(reparsed.dock.auto_arrange_new_icons_right != 0);

    const bogus_json =
        \\{ "dock": { "position": "top" } }
    ;
    try testing.expect(c.as_config_parse_json(bogus_json.ptr, bogus_json.len, reparsed) != 0);
    try testing.expectEqualStrings("bottom", std.mem.sliceTo(&reparsed.dock.position, 0));
}

test "desktop icon planners avoid left dock without collisions, arrange right macOS-style, and round-trip shifts" {
    const mon = c.RECT{ .left = 0, .top = 0, .right = 1920, .bottom = 1080 };
    var items: [4]c.AsDesktopIconPos = std.mem.zeroes([4]c.AsDesktopIconPos);
    support.setWide(&items[0].id, "::{20D04FE0-3AEA-1069-A2D8-08002B30309D}");
    items[0].x = 20;
    items[0].y = 40;
    support.setWide(&items[1].id, "C:\\Users\\Alice\\Desktop\\文档");
    items[1].x = 100;
    items[1].y = 40;
    support.setWide(&items[2].id, "C:\\Users\\Alice\\Desktop\\Notes.lnk");
    items[2].x = 600;
    items[2].y = 40;
    support.setWide(&items[3].id, "C:\\Users\\Alice\\Desktop\\Secondary.lnk");
    items[3].x = -500;
    items[3].y = 40;

    var next_pos: [4]c.AsDesktopIconPos = undefined;
    var moved: [4]c.BOOL = undefined;
    // safe_left = 96, cell_w = 80 -> item[0] shifts +80 to 100, colliding with item[1] which cascades to 180
    const n_avoid = c.as_desktop_icons_plan_left_avoidance(&items, 4, mon, 96, 80, 100, &next_pos, &moved);
    try testing.expectEqual(@as(c_int, 2), n_avoid);
    try testing.expect(moved[0] != 0 and next_pos[0].x >= 96);
    try testing.expect(moved[1] != 0 and next_pos[1].x >= 180);
    try testing.expect(moved[2] == 0 and next_pos[2].x == 600);
    try testing.expect(moved[3] == 0 and next_pos[3].x == -500);

    // Serialize & parse shift records
    var shifts: [2]c.AsDesktopIconShift = std.mem.zeroes([2]c.AsDesktopIconShift);
    shifts[0] = .{ .id = items[0].id, .orig_x = items[0].x, .orig_y = items[0].y, .moved_x = next_pos[0].x, .moved_y = next_pos[0].y };
    shifts[1] = .{ .id = items[1].id, .orig_x = items[1].x, .orig_y = items[1].y, .moved_x = next_pos[1].x, .moved_y = next_pos[1].y };
    var json_buf: [2048]u8 = undefined;
    const jlen = c.as_desktop_icons_serialize_shifts(&shifts, 2, &json_buf, json_buf.len);
    try testing.expect(jlen > 20 and jlen < json_buf.len);

    var parsed: [4]c.AsDesktopIconShift = undefined;
    const plen = c.as_desktop_icons_parse_shifts(&json_buf, jlen, &parsed, 4);
    try testing.expectEqual(@as(c_int, 2), plen);
    try testing.expectEqualSlices(u16, L("::{20D04FE0-3AEA-1069-A2D8-08002B30309D}"), std.mem.sliceTo(&parsed[0].id, 0));
    try testing.expectEqualSlices(u16, L("C:\\Users\\Alice\\Desktop\\文档"), std.mem.sliceTo(&parsed[1].id, 0));
    try testing.expectEqual(@as(c_int, 20), parsed[0].orig_x);
    try testing.expectEqual(next_pos[1].x, parsed[1].moved_x);

    // Simulate user manually dragging item[1] elsewhere; non-forced restore must keep user's new pos
    var cur = next_pos;
    cur[1].x = 900;
    cur[1].y = 300;
    var restored_pos: [4]c.AsDesktopIconPos = undefined;
    var restored_moved: [4]c.BOOL = undefined;
    const n_rest = c.as_desktop_icons_plan_restore(&cur, 4, &parsed, plen, 40, 50, 0, &restored_pos, &restored_moved);
    try testing.expectEqual(@as(c_int, 1), n_rest);
    try testing.expect(restored_moved[0] != 0 and restored_pos[0].x == 20);
    try testing.expect(restored_moved[1] == 0 and restored_pos[1].x == 900);

    // macOS right-side arrangement packs primary monitor icons at right edge (including icons under left Dock),
    // leaving secondary monitor untouched in multi-monitor mode
    const work = c.RECT{ .left = 130, .top = 36, .right = 1920, .bottom = 1080 };
    var right_pos: [4]c.AsDesktopIconPos = undefined;
    var right_moved: [4]c.BOOL = undefined;
    const n_right = c.as_desktop_icons_plan_arrange_right(&items, 4, mon, work, 0, 80, 100, 16, 16, &right_pos, &right_moved);
    try testing.expectEqual(@as(c_int, 3), n_right);
    try testing.expectEqual(@as(c_int, 1920 - 16 - 80), right_pos[0].x);
    try testing.expectEqual(@as(c_int, 36 + 16), right_pos[0].y);
    try testing.expectEqual(@as(c_int, 36 + 16 + 100), right_pos[1].y);
    try testing.expectEqual(@as(c_int, 36 + 16 + 200), right_pos[2].y);
    try testing.expect(right_moved[3] == 0 and right_pos[3].x == -500);

    // Multi-column idempotency: re-running arrange_right on already right-aligned columns must NOT flip-flop columns
    var two_cols: [4]c.AsDesktopIconPos = std.mem.zeroes([4]c.AsDesktopIconPos);
    support.setWide(&two_cols[0].id, "C:\\Users\\Alice\\Desktop\\Col0Row0");
    two_cols[0].x = 1920 - 16 - 80;
    two_cols[0].y = 56;
    support.setWide(&two_cols[1].id, "C:\\Users\\Alice\\Desktop\\Col0Row1");
    two_cols[1].x = 1920 - 16 - 80;
    two_cols[1].y = 156;
    support.setWide(&two_cols[2].id, "C:\\Users\\Alice\\Desktop\\Col1Row0");
    two_cols[2].x = 1920 - 16 - 160;
    two_cols[2].y = 56;
    support.setWide(&two_cols[3].id, "C:\\Users\\Alice\\Desktop\\Col1Row1");
    two_cols[3].x = 1920 - 16 - 160;
    two_cols[3].y = 156;
    const two_row_work = c.RECT{ .left = 0, .top = 40, .right = 1920, .bottom = 260 };
    var idemp_pos: [4]c.AsDesktopIconPos = undefined;
    var idemp_moved: [4]c.BOOL = undefined;
    const n_idemp = c.as_desktop_icons_plan_arrange_right(&two_cols, 4, mon, two_row_work, 1, 80, 100, 16, 16, &idemp_pos, &idemp_moved);
    try testing.expectEqual(@as(c_int, 0), n_idemp);
    try testing.expectEqual(two_cols[0].x, idemp_pos[0].x);
    try testing.expectEqual(two_cols[2].x, idemp_pos[2].x);

    // Resolution shrink in single-monitor mode (include_all=1): brings offscreen icons back onto right edge cleanly
    const shrunk_mon = c.RECT{ .left = 0, .top = 0, .right = 1440, .bottom = 900 };
    const shrunk_work = c.RECT{ .left = 0, .top = 36, .right = 1440, .bottom = 900 };
    const n_shrunk = c.as_desktop_icons_plan_arrange_right(&two_cols, 4, shrunk_mon, shrunk_work, 1, 80, 100, 16, 16, &idemp_pos, &idemp_moved);
    try testing.expectEqual(@as(c_int, 4), n_shrunk);
    try testing.expectEqual(@as(c_int, 1440 - 16 - 80), idemp_pos[0].x);
    try testing.expectEqual(@as(c_int, 36 + 16), idemp_pos[0].y);
    try testing.expectEqual(@as(c_int, 36 + 16 + 100), idemp_pos[1].y);
    try testing.expectEqual(@as(c_int, 36 + 16 + 200), idemp_pos[2].y);
    try testing.expectEqual(@as(c_int, 36 + 16 + 300), idemp_pos[3].y);

    // Placing newly created icons on the right skips occupied slots, wraps columns, and preserves existing left icons
    const small_work = c.RECT{ .left = 0, .top = 40, .right = 1920, .bottom = 260 }; // 2 rows per column (cell_h=100, top_margin=16)
    var batch: [5]c.AsDesktopIconPos = std.mem.zeroes([5]c.AsDesktopIconPos);
    support.setWide(&batch[0].id, "C:\\Users\\Alice\\Desktop\\ExistingRightTop.lnk");
    batch[0].x = 1920 - 16 - 80;
    batch[0].y = 40 + 16;
    support.setWide(&batch[1].id, "C:\\Users\\Alice\\Desktop\\UserLeftKeep.txt");
    batch[1].x = 24;
    batch[1].y = 200;
    support.setWide(&batch[2].id, "C:\\Users\\Alice\\Desktop\\Screenshot1.png");
    batch[2].x = 24;
    batch[2].y = 56;
    support.setWide(&batch[3].id, "C:\\Users\\Alice\\Desktop\\Download2.zip");
    batch[3].x = 24;
    batch[3].y = 156;
    support.setWide(&batch[4].id, "C:\\Users\\Alice\\Desktop\\ExistingCol1Row0.lnk");
    batch[4].x = 1920 - 16 - 160;
    batch[4].y = 40 + 16;
    const is_new = [_]c.BOOL{ 0, 0, 1, 1, 0 };
    var placed_pos: [5]c.AsDesktopIconPos = undefined;
    var placed_moved: [5]c.BOOL = undefined;
    const n_new = c.as_desktop_icons_plan_place_new_right(&batch, 5, &is_new, small_work, 80, 100, 16, 16, &placed_pos, &placed_moved);
    try testing.expectEqual(@as(c_int, 2), n_new);
    try testing.expect(placed_moved[0] == 0 and placed_moved[1] == 0 and placed_moved[4] == 0);
    try testing.expectEqual(@as(c_int, 24), placed_pos[1].x);
    // Screenshot1 takes col 0, row 1; Download2 skips occupied col 1 row 0 and takes col 1, row 1
    try testing.expect(placed_moved[2] != 0);
    try testing.expectEqual(@as(c_int, 1920 - 16 - 80), placed_pos[2].x);
    try testing.expectEqual(@as(c_int, 40 + 16 + 100), placed_pos[2].y);
    try testing.expect(placed_moved[3] != 0);
    try testing.expectEqual(@as(c_int, 1920 - 16 - 160), placed_pos[3].x);
    try testing.expectEqual(@as(c_int, 40 + 16 + 100), placed_pos[3].y);
}
