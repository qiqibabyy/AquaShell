#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <wtypes.h>
#include <shellapi.h>
#include <math.h>
#include <wchar.h>
#include <gdiplus.h>

#include "dock_view.h"

enum { max_items = 16, icon_size = 48, spacing = 8, inset = 8, trash_gap = 13 };

static const DockItem *items;
static int item_count;
static ULONG_PTR graphics_token;
static HDC buffer;
static HBITMAP backing;
static HGDIOBJ old_bitmap;
static GpBitmap *canvas;
static GpGraphics *paint;
static GpBitmap *images[max_items];
static GpFont *label_font;
static UINT dpi = USER_DEFAULT_SCREEN_DPI;
static BOOL dark;
static BOOL animate;
static SIZE dimensions;
static POINT origin;
static double scale[max_items];
static double target[max_items];
static RECT hit_boxes[max_items];
static int hovered = -1;
static double pointer_base;
static double pointer_x;

static int px(int n)
{
    return MulDiv(n, (int)dpi, USER_DEFAULT_SCREEN_DPI);
}

static GpBitmap *read_image(const wchar_t *path)
{
    GpBitmap *image = NULL;
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
        GdipCreateBitmapFromFile(path, &image);
    return image;
}

static GpBitmap *asset_image(const wchar_t *name)
{
    wchar_t path[MAX_PATH];
    DWORD len = GetModuleFileNameW(NULL, path, ARRAYSIZE(path));
    wchar_t *tail = len && len < ARRAYSIZE(path) ? wcsrchr(path, L'\\') : NULL;
    if (!tail) return NULL;
    size_t left = ARRAYSIZE(path) - (size_t)(tail - path);
    if (swprintf(tail, left, L"\\assets\\%ls", name) < 0) return NULL;
    return read_image(path);
}

HICON dock_view_art_icon(const wchar_t *asset)
{
    GpBitmap *image = asset_image(asset);
    if (!image) return NULL;
    HICON icon = NULL;
    GdipCreateHICONFromBitmap(image, &icon);
    GdipDisposeImage(image);
    return icon;
}

static GpBitmap *cached_image(const wchar_t *key, BCRYPT_ALG_HANDLE sha1)
{
    wchar_t source[MAX_PATH], expanded[MAX_PATH], path[MAX_PATH];
    DWORD len = ExpandEnvironmentStringsW(key, expanded, ARRAYSIZE(expanded));
    if (!len || len > ARRAYSIZE(expanded) ||
        swprintf(source, ARRAYSIZE(source), L"%ls|256", expanded) < 0) return NULL;
    CharLowerBuffW(source, lstrlenW(source));
    BYTE encoded[MAX_PATH * 3], hash[20];
    int count = WideCharToMultiByte(CP_UTF8, 0, source, -1, (char *)encoded, sizeof(encoded), NULL, NULL);
    if (!count || BCryptHash(sha1, NULL, 0, encoded, (ULONG)(count - 1), hash, sizeof(hash)) < 0)
        return NULL;
    wchar_t tag[25];
    for (int i = 0; i < 12; ++i) swprintf(tag + i * 2, 3, L"%02X", (unsigned)hash[i]);
    wchar_t local[MAX_PATH];
    len = GetEnvironmentVariableW(L"LOCALAPPDATA", local, ARRAYSIZE(local));
    if (!len || len >= ARRAYSIZE(local) ||
        swprintf(path, ARRAYSIZE(path), L"%ls\\AquaShell\\icon-cache\\%ls.png", local, tag) < 0) return NULL;
    return read_image(path);
}

static GpBitmap *stock_image(const DockItem *item)
{
    HICON icon = NULL;
    if (item->icon_file) {
        wchar_t path[MAX_PATH];
        DWORD len = ExpandEnvironmentStringsW(item->icon_file, path, ARRAYSIZE(path));
        if (len && len <= ARRAYSIZE(path)) ExtractIconExW(path, item->icon_index, &icon, NULL, 1);
    }
    GpBitmap *result = NULL;
    GdipCreateBitmapFromHICON(icon ? icon : LoadIconW(NULL, IDI_APPLICATION), &result);
    if (icon) DestroyIcon(icon);
    return result;
}

BOOL dock_view_init(const DockItem *dock_items, int count)
{
    if (count < 1 || count > max_items) return FALSE;
    GdiplusStartupInput options = {1, NULL, FALSE, TRUE};
    if (GdiplusStartup(&graphics_token, &options, NULL) != Ok) return FALSE;
    dock_view_set_items(dock_items, count);
    return TRUE;
}

void dock_view_set_items(const DockItem *dock_items, int count)
{
    if (count < 1 || count > max_items) return;
    for (int i = 0; i < item_count; i++) {
        if (images[i]) GdipDisposeImage(images[i]);
        images[i] = NULL;
    }
    items = dock_items;
    item_count = count;
    hovered = -1;
    BCRYPT_ALG_HANDLE sha1 = NULL;
    BCryptOpenAlgorithmProvider(&sha1, BCRYPT_SHA1_ALGORITHM, NULL, 0);
    for (int i = 0; i < count; i++) {
        scale[i] = target[i] = 1;
        if (items[i].asset) images[i] = asset_image(items[i].asset);
        if (!images[i] && items[i].cache_key && sha1) images[i] = cached_image(items[i].cache_key, sha1);
        if (!images[i]) images[i] = stock_image(&items[i]);
    }
    if (sha1) BCryptCloseAlgorithmProvider(sha1, 0);
    SHQUERYRBINFO trash = { sizeof(trash), 0, 0 };
    if (SUCCEEDED(SHQueryRecycleBinW(NULL, &trash)) && trash.i64NumItems > 0) {
        GpBitmap *full = asset_image(L"trash-full.png");
        if (full) {
            if (images[count - 1]) GdipDisposeImage(images[count - 1]);
            images[count - 1] = full;
        }
    }
}

static void reset_surface(void)
{
    if (paint) GdipDeleteGraphics(paint);
    if (canvas) GdipDisposeImage(canvas);
    if (old_bitmap) SelectObject(buffer, old_bitmap);
    if (backing) DeleteObject(backing);
    if (buffer) DeleteDC(buffer);
    paint = NULL;
    canvas = NULL;
    old_bitmap = NULL;
    backing = NULL;
    buffer = NULL;
}

static BOOL create_surface(void)
{
    BITMAPINFO bi = {0};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = dimensions.cx;
    bi.bmiHeader.biHeight = -dimensions.cy;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    BYTE *pixels = NULL;
    buffer = CreateCompatibleDC(NULL);
    backing = buffer ? CreateDIBSection(buffer, &bi, DIB_RGB_COLORS, (void **)&pixels, NULL, 0) : NULL;
    if (backing) old_bitmap = SelectObject(buffer, backing);
    if (!old_bitmap || GdipCreateBitmapFromScan0(dimensions.cx, dimensions.cy, dimensions.cx * 4,
        PixelFormat32bppPARGB, pixels, &canvas) != Ok ||
        GdipGetImageGraphicsContext(canvas, &paint) != Ok) {
        reset_surface();
        return FALSE;
    }
    GdipSetSmoothingMode(paint, SmoothingModeAntiAlias);
    GdipSetInterpolationMode(paint, InterpolationModeHighQualityBicubic);
    GdipSetTextRenderingHint(paint, TextRenderingHintAntiAliasGridFit);
    return TRUE;
}

static void rounded(int x, int y, int width, int height, int radius, ARGB fill, ARGB border)
{
    GpPath *path = NULL;
    if (GdipCreatePath(FillModeWinding, &path) != Ok) return;
    int arc = radius * 2;
    GdipAddPathArcI(path, x, y, arc, arc, 180, 90);
    GdipAddPathArcI(path, x + width - arc, y, arc, arc, 270, 90);
    GdipAddPathArcI(path, x + width - arc, y + height - arc, arc, arc, 0, 90);
    GdipAddPathArcI(path, x, y + height - arc, arc, arc, 90, 90);
    GdipClosePathFigure(path);
    GpSolidFill *brush = NULL;
    if (GdipCreateSolidFill(fill, &brush) == Ok) {
        GdipFillPath(paint, brush, path);
        GdipDeleteBrush(brush);
    }
    GpPen *pen = NULL;
    if (GdipCreatePen1(border, 1, UnitPixel, &pen) == Ok) {
        GdipDrawPath(paint, pen, path);
        GdipDeletePen(pen);
    }
    GdipDeletePath(path);
}

static double width_at(int i, BOOL base)
{
    return px(icon_size) * (base ? 1 : scale[i]) + px(spacing);
}

static double total_width(BOOL base)
{
    double width = 2 * px(inset);
    for (int i = 0; i < item_count; i++) {
        if (items[i].separator_before) width += px(trash_gap);
        width += width_at(i, base);
    }
    return width;
}

static double map_base_pointer(void)
{
    double logical = px(inset), rendered = logical;
    for (int i = 0; i < item_count; ++i) {
        if (items[i].separator_before) logical += px(trash_gap), rendered += px(trash_gap);
        double base_width = width_at(i, TRUE), current_width = width_at(i, FALSE);
        if (pointer_base < logical + base_width)
            return rendered + max(0, pointer_base - logical) * current_width / base_width;
        logical += base_width;
        rendered += current_width;
    }
    return rendered;
}

static void draw_label(int left, int top)
{
    if (hovered < 0 || !label_font) return;
    const wchar_t *name = items[hovered].label;
    RectF area = {0, 0, (REAL)dimensions.cx, (REAL)px(30)}, bounds = {0};
    if (GdipMeasureString(paint, name, -1, label_font, &area, NULL, &bounds, NULL, NULL) != Ok) return;
    int width = (int)ceil(bounds.Width) + 2 * px(8);
    int height = px(24);
    left = max(1, min(left - width / 2, dimensions.cx - width - 1));
    top = max(1, top - height - px(8));
    rounded(left, top, width, height, px(7), dark ? 0xE6323234 : 0xEBF6F6F8,
        dark ? 0x35FFFFFF : 0x1A000000);
    GpSolidFill *ink = NULL;
    if (GdipCreateSolidFill(dark ? 0xF5FFFFFF : 0xE6000000, &ink) != Ok) return;
    RectF text = {(REAL)(left + px(8)), (REAL)(top + px(4)), (REAL)width, (REAL)height};
    GdipDrawString(paint, name, -1, label_font, &text, NULL, ink);
    GdipDeleteBrush(ink);
}

void dock_view_paint(HWND window)
{
    if (!paint) return;
    GdipGraphicsClear(paint, 0);
    double width = total_width(FALSE);
    double left = (dimensions.cx - width) / 2;
    if (hovered >= 0 && animate) left = max(1, min(pointer_x - map_base_pointer(), dimensions.cx - width - 1));
    int tray_height = px(icon_size + 20);
    int bottom = dimensions.cy - px(4);
    rounded((int)left, bottom - tray_height, (int)ceil(width), tray_height, px(20),
        dark ? 0xB81E1E1E : 0xC7F5F5F7, dark ? 0x38FFFFFF : 0x1A000000);
    int icon_floor = bottom - px(12);
    double x = left + px(inset);
    int label_x = 0, label_top = 0;
    for (int i = 0; i < item_count; i++) {
        if (items[i].separator_before) {
            GpPen *pen = NULL;
            if (GdipCreatePen1(dark ? 0x1FFFFFFF : 0x1F000000, 1, UnitPixel, &pen) == Ok) {
                int middle = (int)(x + px(trash_gap) / 2);
                GdipDrawLineI(paint, pen, middle, bottom - px(57), middle, bottom - px(17));
                GdipDeletePen(pen);
            }
            x += px(trash_gap);
        }
        double cell = width_at(i, FALSE);
        int size = (int)round(px(icon_size) * scale[i]);
        int icon_x = (int)round(x + (cell - size) / 2);
        int top = icon_floor - size;
        if (images[i]) GdipDrawImageRectI(paint, images[i], icon_x, top, size, size);
        if (items[i].window) {
            GpSolidFill *dot = NULL;
            if (GdipCreateSolidFill(dark ? 0xC8FFFFFF : 0xB3000000, &dot) == Ok) {
                int dot_size = px(4);
                GdipFillEllipseI(paint, dot, icon_x + (size - dot_size) / 2, bottom - px(8), dot_size, dot_size);
                GdipDeleteBrush(dot);
            }
        }
        hit_boxes[i] = (RECT){(int)x, top, (int)ceil(x + cell), bottom};
        if (hovered == i) label_x = icon_x + size / 2, label_top = top;
        x += cell;
    }
    draw_label(label_x, label_top);
    POINT start = {0, 0};
    BLENDFUNCTION alpha = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(window, NULL, &origin, &dimensions, buffer, &start, 0, &alpha, ULW_ALPHA);
}

void dock_view_layout(HWND window, const RECT *work, UINT new_dpi, BOOL new_dark, BOOL animations)
{
    dpi = new_dpi;
    dark = new_dark;
    animate = animations;
    int width = min(work->right - work->left, (int)total_width(TRUE) + px(350));
    int height = px(151);
    origin = (POINT){work->left + (work->right - work->left - width) / 2, work->bottom - height};
    if (dimensions.cx != width || dimensions.cy != height || !paint) {
        dimensions = (SIZE){width, height};
        reset_surface();
        if (!create_surface()) return;
    }
    if (label_font) GdipDeleteFont(label_font);
    label_font = NULL;
    GpFontFamily *family = NULL;
    if (GdipCreateFontFamilyFromName(L"Microsoft YaHei UI", NULL, &family) != Ok)
        GdipGetGenericFontFamilySansSerif(&family);
    if (family) {
        GdipCreateFont(family, (REAL)px(12), FontStyleRegular, UnitPixel, &label_font);
        GdipDeleteFontFamily(family);
    }
    SetWindowPos(window, HWND_TOPMOST, origin.x, origin.y, width, height, SWP_NOACTIVATE);
    dock_view_paint(window);
}

int dock_view_hit(int x, int y)
{
    POINT point = {x, y};
    for (int i = 0; i < item_count; i++)
        if (PtInRect(&hit_boxes[i], point)) return i;
    return -1;
}

void dock_view_move(HWND window, int x, int y)
{
    hovered = dock_view_hit(x, y);
    pointer_x = x;
    double base = px(inset);
    for (int i = 0; i < hovered; i++) {
        if (items[i].separator_before) base += px(trash_gap);
        base += width_at(i, TRUE);
    }
    if (hovered >= 0) {
        if (items[hovered].separator_before) base += px(trash_gap);
        RECT cell = hit_boxes[hovered];
        pointer_base = base + (x - cell.left) * width_at(hovered, TRUE) / (cell.right - cell.left);
    }
    base = px(inset);
    for (int i = 0; i < item_count; i++) {
        if (items[i].separator_before) base += px(trash_gap);
        double distance = fabs(pointer_base - base - width_at(i, TRUE) / 2) / px(icon_size + spacing);
        target[i] = hovered >= 0 && distance < 3 ? 1 + 0.4 * (1 + cos(3.141592653589793 * distance / 3)) : 1;
        base += width_at(i, TRUE);
    }
    dock_view_tick(window);
}

void dock_view_leave(HWND window)
{
    hovered = -1;
    for (int i = 0; i < item_count; i++) target[i] = 1;
    dock_view_tick(window);
}

void dock_view_tick(HWND window)
{
    BOOL moving = FALSE;
    for (int i = 0; i < item_count; i++) {
        double change = target[i] - scale[i];
        if (!animate || fabs(change) < 0.003) scale[i] = target[i];
        else {
            scale[i] += change * 0.37;
            moving = TRUE;
        }
    }
    dock_view_paint(window);
    if (moving) SetTimer(window, dock_animation_timer, 16, NULL);
    else KillTimer(window, dock_animation_timer);
}

BOOL dock_view_check_hover(HWND window)
{
    if (!paint || item_count < 2) return FALSE;
    RECT first = hit_boxes[0];
    dock_view_move(window, (first.left + first.right) / 2, (first.top + first.bottom) / 2);
    for (int i = 0; i < 24; i++) dock_view_tick(window);
    BOOL enlarged = hovered == 0 && scale[0] > 1.7 && scale[1] > 1 && scale[1] < scale[0];
    dock_view_leave(window);
    for (int i = 0; i < 24; i++) dock_view_tick(window);
    return enlarged && scale[0] == 1 && scale[1] == 1;
}

void dock_view_shutdown(void)
{
    for (int i = 0; i < item_count; i++) if (images[i]) GdipDisposeImage(images[i]);
    if (label_font) GdipDeleteFont(label_font);
    reset_surface();
    if (graphics_token) GdiplusShutdown(graphics_token);
}
