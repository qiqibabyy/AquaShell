#include "popup_menu.h"
#include "tray_overflow.h"
#include "../render/render.h"
#include <windowsx.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static const wchar_t k_popup_menu_class[] = L"AquaShell.PopupMenu";

enum {
    k_timer_submenu = 1,
    k_timer_scroll,
    k_timer_tooltip,
    k_submenu_delay_ms = 250,
    k_scroll_delay_ms = 110,
    k_tooltip_delay_ms = 550
};

typedef struct {
    AsMenuEntry entry;
    AsVisual *visual;
    AsVisual *icon;
    RECT rc;
    int height;
    BOOL clipped;
    BOOL painted;
    BOOL painted_hover;
} MenuRow;

typedef struct {
    HWND hwnd;
    AsWindow *window;
    MenuRow rows[AS_MAX_POPUP_MENU_ITEMS];
    int count, width, height, padding, first, end, last_first, hovered;
    unsigned columns;
    int scroll_dir, wheel_delta;
    BOOL pageable;
    AsVisual *up_arrow, *down_arrow;
} Popup;

enum { MENU_CHECK_COLUMN = 1, MENU_ICON_COLUMN = 2 };

static Popup g_root, g_child;
static Popup *g_keyboard;
static HINSTANCE g_instance;
static UINT g_dpi = USER_DEFAULT_SCREEN_DPI;
static RECT g_work;
static BOOL g_dark, g_closing;
static int g_submenu_parent = -1;
static AsMenuSubmenu g_submenus[AS_MAX_POPUP_MENU_ITEMS];
static int g_submenu_count;
static AsPopupSelectCallback g_on_select;
static AsPopupDismissCallback g_on_dismiss;
static void *g_ctx;
static POINT g_anchor;
static BOOL g_above;
static AsPopupAlignX g_align_x;

static int px(int logical) { return as_dpi_scale(logical, g_dpi); }

static BOOL selectable(const MenuRow *row)
{
    return row->entry.enabled && !row->entry.separator && !row->entry.header;
}

static const AsMenuSubmenu *find_submenu(int id)
{
    if (id <= 0) return NULL;
    for (int i = 0; i < g_submenu_count; i++) {
        if (g_submenus[i].id == id) return &g_submenus[i];
    }
    return NULL;
}

static AsColor muted_color(void)
{
    return g_dark ? as_rgba(188, 188, 195, 255) : as_rgba(99, 99, 106, 255);
}

static AsTextStyle text_style(const MenuRow *r, BOOL hover)
{
    AsColor color = g_dark ? as_rgba(242, 242, 244, 255) : as_rgba(20, 20, 22, 255);
    if (r->entry.header) color = muted_color();
    else if (hover) color = as_rgba(255, 255, 255, 255);
    else if (r->entry.danger) {
        color = g_dark ? as_rgba(255, 69, 58, 255) : as_rgba(215, 0, 21, 255);
    }
    return (AsTextStyle){ L"Microsoft YaHei UI", (float)px(r->entry.header ? 11 : 13),
        r->entry.bold || r->entry.header ? 600 : 400, color, AS_TEXT_ALIGN_LEFT, TRUE };
}

static int check_width(const Popup *p) { return p->columns & MENU_CHECK_COLUMN ? px(18) : 0; }
static int icon_width(const Popup *p) { return p->columns & MENU_ICON_COLUMN ? px(22) : 0; }

static const wchar_t *row_hint(const Popup *p, const MenuRow *r, wchar_t *buffer, size_t cap)
{
    if (p == &g_root && find_submenu(r->entry.submenu_id)) {
        swprintf(buffer, cap, r->entry.hint[0] ? L"%ls  \u203A" : L"\u203A", r->entry.hint);
        return buffer;
    }
    return r->entry.hint;
}

static BOOL paint_row(Popup *p, int i)
{
    MenuRow *r = &p->rows[i];
    if (!r->visual) r->visual = as_visual_create(p->window);
    if (!r->visual) return FALSE;
    int w = r->rc.right - r->rc.left;
    int h = r->height;
    int y = r->rc.top;
    BOOL hover = i == p->hovered && selectable(r);
    if (!r->painted || r->painted_hover != hover) {
        BOOL ok;
        if (r->entry.separator) {
            AsColor line = g_dark ? as_rgba(255, 255, 255, 36) : as_rgba(0, 0, 0, 28);
            ok = as_visual_render_solid_bar(r->visual, w, 1, line, as_rgba(0, 0, 0, 0));
        } else {
            AsTextStyle style = text_style(r, hover);
            AsColor accent = r->entry.danger
                ? (g_dark ? as_rgba(255, 69, 58, 232) : as_rgba(220, 38, 38, 232))
                : as_render_ui_accent(g_dark);
            if (!r->entry.danger) accent.a = 235;
            AsColor hint = hover ? as_rgba(255, 255, 255, 215) : muted_color();
            wchar_t hint_buf[72];
            ok = as_visual_render_menu_row(r->visual, w, h, hover, r->entry.checked && !r->entry.header,
                r->entry.enabled || r->entry.header, r->entry.text,
                row_hint(p, r, hint_buf, ARRAYSIZE(hint_buf)), style, accent, style.color, hint,
                (float)px(6), px(8), r->entry.header ? 0 : check_width(p), r->entry.header ? 0 : icon_width(p));
        }
        if (!ok) return FALSE;
        r->painted = TRUE;
        r->painted_hover = hover;
    }
    if (r->entry.separator) y += h / 2;
    as_visual_set_transform(r->visual, (float)r->rc.left, (float)y, 1.0f, 1.0f);
    as_visual_set_visible(r->visual, TRUE);
    if (r->entry.icon && !r->entry.separator && !r->entry.header) {
        int side = px(16);
        if (!r->icon) {
            r->icon = as_visual_create(p->window);
            if (!r->icon || !as_visual_render_bitmap(r->icon, r->entry.icon, side, side)) return FALSE;
        }
        as_visual_set_transform(r->icon, (float)(r->rc.left + px(8) + check_width(p)),
            (float)(r->rc.top + (h - side) / 2), 1.0f, 1.0f);
        as_visual_set_opacity(r->icon, r->entry.enabled ? 1.0f : 0.48f);
        as_visual_set_visible(r->icon, TRUE);
    }
    return TRUE;
}

static int scroll_band(const Popup *p) { return p->pageable ? px(18) : 0; }

static BOOL update_rows(Popup *p)
{
    int y = p->padding + scroll_band(p);
    int bottom = p->height - p->padding - scroll_band(p);
    int end = p->first;
    while (end < p->count && y + p->rows[end].height <= bottom) {
        MenuRow *r = &p->rows[end];
        int left = p->padding + (r->entry.separator ? px(10) : 0);
        r->rc = (RECT){ left, y, p->width - left, y + r->height };
        if (!paint_row(p, end)) return FALSE;
        y += r->height;
        end++;
    }
    p->end = end;
    for (int i = 0; i < p->count; i++) {
        if (i >= p->first && i < end) continue;
        as_visual_set_visible(p->rows[i].visual, FALSE);
        as_visual_set_visible(p->rows[i].icon, FALSE);
    }
    BOOL can_up = p->first > 0;
    BOOL can_down = p->end < p->count;
    as_visual_set_visible(p->up_arrow, can_up);
    as_visual_set_visible(p->down_arrow, can_down);
    as_window_commit(p->window);
    return TRUE;
}

static BOOL row_visible(const Popup *p, int i) { return i >= p->first && i < p->end; }

static int hit_row(const Popup *p, POINT pt)
{
    for (int i = p->first; i < p->end; i++) {
        if (PtInRect(&p->rows[i].rc, pt)) return i;
    }
    return -1;
}

static void set_hover(Popup *p, int next)
{
    if (p->hovered == next) return;
    int prev = p->hovered;
    p->hovered = next;
    if (row_visible(p, prev)) paint_row(p, prev);
    if (row_visible(p, next)) paint_row(p, next);
    as_window_commit(p->window);
}

static void free_popup(Popup *p)
{
    if (p->window) as_window_destroy(p->window);
    HWND hwnd = p->hwnd;
    p->hwnd = NULL;
    p->window = NULL;
    if (hwnd) DestroyWindow(hwnd);
    memset(p, 0, sizeof(*p));
    p->hovered = -1;
}

static void close_child(void)
{
    if (g_root.hwnd) KillTimer(g_root.hwnd, k_timer_submenu);
    if (!g_child.hwnd) return;
    as_tray_tip_hide();
    g_submenu_parent = -1;
    g_keyboard = &g_root;
    free_popup(&g_child);
}

static void destroy_menu(BOOL fire_dismiss, int command)
{
    if (g_closing) return;
    g_closing = TRUE;
    AsPopupSelectCallback select = g_on_select;
    AsPopupDismissCallback dismiss = g_on_dismiss;
    void *ctx = g_ctx;
    g_on_select = NULL;
    g_on_dismiss = NULL;
    g_ctx = NULL;
    close_child();
    g_keyboard = NULL;
    as_tray_tip_hide();
    free_popup(&g_root);
    for (int i = 0; i < g_submenu_count; i++) free((void *)g_submenus[i].entries);
    g_submenu_count = 0;
    g_closing = FALSE;
    if (fire_dismiss && dismiss) dismiss(ctx);
    if (command > 0 && select) select(command, ctx);
}

static void scroll_rows(Popup *p, int delta)
{
    int next = max(0, min(p->last_first, p->first + delta));
    if (next == p->first) return;
    if (p == &g_root) close_child();
    KillTimer(p->hwnd, k_timer_tooltip);
    as_tray_tip_hide();
    p->hovered = -1;
    p->first = next;
    update_rows(p);
}

static void move_selection(Popup *p, int delta)
{
    if (!p->count) return;
    int start = p->hovered;
    if (start < 0) start = delta > 0 ? p->count - 1 : 0;
    for (int step = 1; step <= p->count; step++) {
        int i = (start + p->count + step * delta) % p->count;
        if (!selectable(&p->rows[i])) continue;
        if (!row_visible(p, i)) {
            p->first = min(i, p->last_first);
            update_rows(p);
        }
        set_hover(p, i);
        return;
    }
}

static BOOL create_popup(Popup *p, HWND owner, const AsMenuEntry *entries, int count,
    POINT anchor, BOOL above, AsPopupAlignX align_x, const RECT *parent_row);

static void open_submenu(int i, BOOL via_keyboard)
{
    Popup *p = &g_root;
    if (!row_visible(p, i) || !selectable(&p->rows[i])) return;
    const AsMenuSubmenu *sub = find_submenu(p->rows[i].entry.submenu_id);
    if (!sub) return;
    if (g_submenu_parent != i || !g_child.hwnd) {
        close_child();
        RECT row = p->rows[i].rc;
        MapWindowPoints(p->hwnd, NULL, (POINT *)&row, 2);
        if (!create_popup(&g_child, p->hwnd, sub->entries, sub->count,
                (POINT){ row.right, row.top }, FALSE, AS_POPUP_ALIGN_LEFT, &row)) {
            free_popup(&g_child);
            return;
        }
        g_submenu_parent = i;
        SetWindowPos(g_child.hwnd, HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    if (via_keyboard) {
        g_keyboard = &g_child;
        if (g_child.hovered < 0) move_selection(&g_child, 1);
    }
}

static void activate_row(Popup *p, int i)
{
    if (!row_visible(p, i)) return;
    if (!selectable(&p->rows[i])) {
        int unavailable = p->rows[i].entry.unavailable_command_id;
        if (unavailable > 0) destroy_menu(TRUE, unavailable);
        return;
    }
    if (p == &g_root && find_submenu(p->rows[i].entry.submenu_id)) {
        open_submenu(i, TRUE);
    } else if (p->rows[i].entry.command_id > 0) {
        destroy_menu(TRUE, p->rows[i].entry.command_id);
    }
}

static void on_mouse_move(Popup *p, POINT pt)
{
    TRACKMOUSEEVENT track = { sizeof(track), TME_LEAVE, p->hwnd, 0 };
    TrackMouseEvent(&track);
    int band = scroll_band(p);
    int dir = 0;
    if (band && pt.y < p->padding + band && p->first > 0) dir = -1;
    if (band && pt.y >= p->height - p->padding - band && p->end < p->count) dir = 1;
    if (dir != p->scroll_dir) {
        p->scroll_dir = dir;
        KillTimer(p->hwnd, k_timer_scroll);
        if (dir) SetTimer(p->hwnd, k_timer_scroll, k_scroll_delay_ms, NULL);
    }
    int i = hit_row(p, pt);
    if (i >= 0 && !selectable(&p->rows[i])) i = -1;
    if (i == p->hovered) return;
    g_keyboard = p;
    KillTimer(p->hwnd, k_timer_tooltip);
    as_tray_tip_hide();
    if (p == &g_root) {
        close_child();
        if (i >= 0 && find_submenu(p->rows[i].entry.submenu_id)) {
            SetTimer(p->hwnd, k_timer_submenu, k_submenu_delay_ms, NULL);
        }
    }
    set_hover(p, i);
    if (i >= 0 && p->rows[i].clipped && p->rows[i].entry.tooltip[0]) {
        SetTimer(p->hwnd, k_timer_tooltip, k_tooltip_delay_ms, NULL);
    }
}

static void handle_key(WPARAM key)
{
    Popup *p = g_keyboard ? g_keyboard : &g_root;
    if (p->hwnd) {
        KillTimer(p->hwnd, k_timer_tooltip);
        KillTimer(p->hwnd, k_timer_scroll);
        p->scroll_dir = 0;
    }
    as_tray_tip_hide();
    switch (key) {
    case VK_ESCAPE: destroy_menu(TRUE, 0); break;
    case VK_DOWN:
    case VK_UP:
        if (p == &g_root) close_child();
        move_selection(p, key == VK_DOWN ? 1 : -1);
        break;
    case VK_LEFT:
        if (g_child.hwnd) close_child();
        break;
    case VK_RIGHT:
        if (p == &g_root) open_submenu(p->hovered, TRUE);
        break;
    case VK_RETURN:
        activate_row(p, p->hovered);
        break;
    }
}

static LRESULT CALLBACK popup_wnd_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
{
    if (message == WM_NCCREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lp;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return TRUE;
    }
    Popup *p = (Popup *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!p || p->hwnd != hwnd) return DefWindowProcW(hwnd, message, wp, lp);
    POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEACTIVATE: return p == &g_child ? MA_NOACTIVATE : MA_ACTIVATE;
    case WM_MOUSEMOVE:
        on_mouse_move(p, pt);
        return 0;
    case WM_MOUSELEAVE:
        KillTimer(hwnd, k_timer_scroll);
        KillTimer(hwnd, k_timer_tooltip);
        p->scroll_dir = 0;
        as_tray_tip_hide();
        if (p == &g_root && !g_child.hwnd) {
            KillTimer(hwnd, k_timer_submenu);
            set_hover(p, -1);
        }
        return 0;
    case WM_MOUSEWHEEL: {
        if (g_child.hwnd && p == &g_root) {
            RECT child;
            if (GetWindowRect(g_child.hwnd, &child) && PtInRect(&child, pt)) p = &g_child;
        }
        p->wheel_delta += GET_WHEEL_DELTA_WPARAM(wp);
        int ticks = p->wheel_delta / WHEEL_DELTA;
        if (ticks) {
            p->wheel_delta %= WHEEL_DELTA;
            scroll_rows(p, -ticks * 3);
        }
        return 0;
    }
    case WM_TIMER:
        if (wp == k_timer_submenu) {
            KillTimer(hwnd, wp);
            if (p == &g_root) open_submenu(p->hovered, FALSE);
        } else if (wp == k_timer_scroll) {
            scroll_rows(p, p->scroll_dir);
        } else if (wp == k_timer_tooltip) {
            KillTimer(hwnd, wp);
            if (row_visible(p, p->hovered)) {
                MenuRow *row = &p->rows[p->hovered];
                RECT rc = row->rc;
                MapWindowPoints(hwnd, NULL, (POINT *)&rc, 2);
                as_tray_tip_show(row->entry.tooltip, rc);
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (scroll_band(p) && pt.y < p->padding + scroll_band(p)) scroll_rows(p, -1);
        else if (scroll_band(p) && pt.y >= p->height - p->padding - scroll_band(p)) scroll_rows(p, 1);
        else activate_row(p, hit_row(p, pt));
        return 0;
    case WM_RBUTTONUP:
    case WM_CLOSE:
        destroy_menu(TRUE, 0);
        return 0;
    case WM_KEYDOWN:
        handle_key(wp);
        return 0;
    case WM_ACTIVATE:
        if (p == &g_root && LOWORD(wp) == WA_INACTIVE && !g_closing) destroy_menu(TRUE, 0);
        return 0;
    case WM_KILLFOCUS:
        if (p == &g_root && !g_closing) destroy_menu(TRUE, 0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wp, lp);
}

static BOOL create_popup(Popup *p, HWND owner, const AsMenuEntry *entries, int count,
    POINT anchor, BOOL above, AsPopupAlignX align_x, const RECT *parent_row)
{
    p->hovered = -1;
    p->padding = px(6);
    int body_height = 0;
    for (int i = 0; i < count && p->count < AS_MAX_POPUP_MENU_ITEMS; i++) {
        const AsMenuEntry *e = &entries[i];
        if (e->separator && (!p->count || p->rows[p->count - 1].entry.separator)) continue;
        MenuRow *r = &p->rows[p->count++];
        r->entry = *e;
        r->height = px(e->separator ? 9 : (e->header ? 23 : 28));
        body_height += r->height;
        if (!e->header && !e->separator) {
            if (e->checked) p->columns |= MENU_CHECK_COLUMN;
            if (e->icon) p->columns |= MENU_ICON_COLUMN;
        }
    }
    if (p->count && p->rows[p->count - 1].entry.separator) body_height -= p->rows[--p->count].height;
    if (!p->count) return FALSE;

    int max_width = min(px(380), g_work.right - g_work.left - px(12));
    int max_height = g_work.bottom - g_work.top - px(32);
    p->width = min(px(210), max_width);
    p->height = min(body_height + 2 * p->padding, max_height);
    p->pageable = p->height < body_height + 2 * p->padding;
    int viewport = p->height - 2 * (p->padding + scroll_band(p));
    if (max_width < px(60) || viewport < px(28)) return FALSE;

    for (int i = 0; i < p->count; i++) {
        MenuRow *r = &p->rows[i];
        if (r->entry.separator) continue;
        SIZE size = {0}, hint_size = {0};
        AsTextStyle style = text_style(r, FALSE);
        style.ellipsis = FALSE;
        as_visual_measure_text(r->entry.text, style, 8192.0f, (float)r->height, &size);
        wchar_t hint_buf[72];
        const wchar_t *hint = row_hint(p, r, hint_buf, ARRAYSIZE(hint_buf));
        int reserve = 0;
        if (hint[0]) {
            style.font_size_px -= 1.0f;
            as_visual_measure_text(hint, style, (float)max_width * 0.5f, (float)r->height, &hint_size);
            reserve = hint_size.cx + px(18);
        }
        int columns = r->entry.header ? 0 : check_width(p) + icon_width(p);
        int needed = size.cx + reserve + columns + 2 * (p->padding + px(8));
        r->clipped = needed > max_width;
        p->width = max(p->width, min(max_width, needed + px(8)));
    }
    int tail = 0;
    p->last_first = p->count;
    while (p->last_first > 0 && tail + p->rows[p->last_first - 1].height <= viewport) {
        tail += p->rows[--p->last_first].height;
    }

    int left = align_x == AS_POPUP_ALIGN_CENTER ? (anchor.x - p->width / 2)
        : (align_x == AS_POPUP_ALIGN_RIGHT ? (anchor.x - p->width) : anchor.x);
    int top = above ? anchor.y - p->height : anchor.y;
    int margin = px(6);
    if (parent_row) {
        left = parent_row->right;
        if (left + p->width > g_work.right - margin) left = parent_row->left - p->width;
        top = parent_row->top - p->padding;
    }
    left = max(g_work.left + margin, min(left, g_work.right - margin - p->width));
    top = max(g_work.top + margin, min(top, g_work.bottom - margin - p->height));
    DWORD style = WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP;
    if (p == &g_child) style |= WS_EX_NOACTIVATE;
    p->hwnd = CreateWindowExW(style, k_popup_menu_class, L"AquaShell \u83DC\u5355", WS_POPUP,
        left, top, p->width, p->height, owner, NULL, g_instance, p);
    if (!p->hwnd) return FALSE;
    p->window = as_window_attach(p->hwnd);
    if (!p->window) return FALSE;

    AsColor tint = g_dark ? as_rgba(32, 32, 35, 206) : as_rgba(246, 246, 248, 212);
    as_window_set_acrylic(p->window, tint, g_dark, AS_CORNER_ROUND);
    AsVisual *bg = as_visual_create(p->window);
    if (!bg) return FALSE;
    AsColor fill = as_window_has_acrylic(p->window) ? as_rgba(0, 0, 0, 0)
        : (g_dark ? as_rgba(34, 34, 38, 246) : as_rgba(248, 248, 250, 248));
    AsColor border = g_dark ? as_rgba(255, 255, 255, 42) : as_rgba(0, 0, 0, 28);
    if (!as_visual_render_round_rect_in_canvas(bg, p->width, p->height, 0, 0, (float)p->width,
            (float)p->height, (float)px(10), fill, border, 1.0f)) return FALSE;
    if (p->pageable) {
        p->up_arrow = as_visual_create(p->window);
        p->down_arrow = as_visual_create(p->window);
        if (!p->up_arrow || !p->down_arrow) return FALSE;
        AsTextStyle arrows = { L"Segoe UI", (float)px(11), 600, muted_color(), AS_TEXT_ALIGN_CENTER, FALSE };
        int band = scroll_band(p);
        if (!as_visual_render_text(p->up_arrow, p->width, band, L"\u25B4", arrows) ||
            !as_visual_render_text(p->down_arrow, p->width, band, L"\u25BE", arrows)) return FALSE;
        as_visual_set_transform(p->up_arrow, 0, (float)p->padding, 1, 1);
        as_visual_set_transform(p->down_arrow, 0, (float)(p->height - p->padding - band), 1, 1);
    }
    return update_rows(p);
}

BOOL as_popup_menu_show_with_submenus_ex(HINSTANCE instance, HWND owner,
    const AsMenuEntry *entries, int count, const AsMenuSubmenu *submenus, int submenu_count,
    POINT anchor, BOOL above, AsPopupAlignX align_x, UINT dpi, BOOL dark,
    AsPopupSelectCallback select, AsPopupDismissCallback dismiss, void *ctx)
{
    as_popup_menu_close();
    if (!entries || count <= 0 || !as_render_init()) return FALSE;
    g_instance = instance;
    g_dpi = dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
    g_dark = dark;
    MONITORINFO mi = {0};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &mi)) return FALSE;
    g_work = mi.rcWork;
    WNDCLASSW wc = {0};
    wc.hInstance = instance;
    wc.lpszClassName = k_popup_menu_class;
    wc.lpfnWndProc = popup_wnd_proc;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return FALSE;

    for (int i = 0; submenus && i < submenu_count && g_submenu_count < AS_MAX_POPUP_MENU_ITEMS; i++) {
        const AsMenuSubmenu *sub = &submenus[i];
        if (sub->id <= 0 || !sub->entries || sub->count <= 0 || find_submenu(sub->id)) continue;
        int n = min(sub->count, AS_MAX_POPUP_MENU_ITEMS);
        AsMenuEntry *copy = (AsMenuEntry *)malloc((size_t)n * sizeof(*copy));
        if (!copy) {
            destroy_menu(FALSE, 0);
            return FALSE;
        }
        memcpy(copy, sub->entries, (size_t)n * sizeof(*copy));
        g_submenus[g_submenu_count++] = (AsMenuSubmenu){ sub->id, copy, n };
    }

    if (!create_popup(&g_root, owner, entries, count, anchor, above, align_x, NULL)) {
        destroy_menu(FALSE, 0);
        return FALSE;
    }
    g_keyboard = &g_root;
    g_anchor = anchor;
    g_above = above;
    g_align_x = align_x;
    g_on_select = select;
    g_on_dismiss = dismiss;
    g_ctx = ctx;
    ShowWindow(g_root.hwnd, SW_SHOW);
    SetForegroundWindow(g_root.hwnd);
    return TRUE;
}

BOOL as_popup_menu_show_with_submenus(HINSTANCE instance, HWND owner,
    const AsMenuEntry *entries, int count, const AsMenuSubmenu *submenus, int submenu_count,
    POINT anchor, BOOL above, BOOL center_x, UINT dpi, BOOL dark,
    AsPopupSelectCallback select, AsPopupDismissCallback dismiss, void *ctx)
{
    return as_popup_menu_show_with_submenus_ex(instance, owner, entries, count, submenus, submenu_count,
        anchor, above, center_x ? AS_POPUP_ALIGN_CENTER : AS_POPUP_ALIGN_LEFT, dpi, dark,
        select, dismiss, ctx);
}

BOOL as_popup_menu_show(HINSTANCE instance, HWND owner, const AsMenuEntry *entries, int count,
    POINT anchor, BOOL above, BOOL center_x, UINT dpi, BOOL dark,
    AsPopupSelectCallback select, AsPopupDismissCallback dismiss, void *ctx)
{
    return as_popup_menu_show_with_submenus(instance, owner, entries, count, NULL, 0, anchor,
        above, center_x, dpi, dark, select, dismiss, ctx);
}

BOOL as_popup_menu_replace_entries(const AsMenuEntry *entries, int count)
{
    if (!g_root.hwnd || !entries || count <= 0 || g_closing) return FALSE;
    Popup *old = (Popup *)malloc(sizeof(*old));
    if (!old) return FALSE;
    int submenu = g_child.hwnd ? g_root.rows[g_submenu_parent].entry.submenu_id : 0;
    BOOL was_child = g_keyboard == &g_child;
    close_child();
    as_tray_tip_hide();
    if (g_root.hovered >= 0) KillTimer(g_root.hwnd, k_timer_tooltip);
    *old = g_root;
    SetWindowLongPtrW(old->hwnd, GWLP_USERDATA, (LONG_PTR)old);
    HWND owner = GetWindow(old->hwnd, GW_OWNER);
    memset(&g_root, 0, sizeof(g_root));
    if (!create_popup(&g_root, owner, entries, count, g_anchor, g_above, g_align_x, NULL)) {
        free_popup(&g_root);
        g_root = *old;
        SetWindowLongPtrW(old->hwnd, GWLP_USERDATA, (LONG_PTR)&g_root);
        free(old);
        return FALSE;
    }
    if (old->hovered >= 0) {
        const AsMenuEntry *selected = &old->rows[old->hovered].entry;
        for (int i = 0; i < g_root.count; i++) {
            const AsMenuEntry *next = &g_root.rows[i].entry;
            if (!selectable(&g_root.rows[i]) || next->command_id != selected->command_id ||
                next->submenu_id != selected->submenu_id || wcscmp(next->text, selected->text)) continue;
            if (!row_visible(&g_root, i)) {
                g_root.first = min(i, g_root.last_first);
                update_rows(&g_root);
            }
            set_hover(&g_root, i);
            break;
        }
    }
    g_keyboard = &g_root;
    ShowWindow(g_root.hwnd, SW_SHOW);
    SetForegroundWindow(g_root.hwnd);
    free_popup(old);
    free(old);
    if (submenu && g_root.hovered >= 0 && g_root.rows[g_root.hovered].entry.submenu_id == submenu) {
        open_submenu(g_root.hovered, was_child);
    }
    return TRUE;
}

void as_popup_menu_close(void)
{
    if (g_root.hwnd || g_root.window) destroy_menu(TRUE, 0);
}

BOOL as_popup_menu_is_open(void) { return g_root.hwnd && IsWindow(g_root.hwnd); }

static void selftest_select(int command, void *ctx) { *(int *)ctx = command; }

BOOL as_popup_menu_selftest(HINSTANCE instance, HWND owner, UINT dpi, BOOL dark)
{
    AsRenderStats before = as_render_get_stats();
    AsMenuEntry *items = (AsMenuEntry *)calloc(AS_MAX_POPUP_MENU_ITEMS, sizeof(*items));
    if (!items) return FALSE;
    for (int i = 0; i < AS_MAX_POPUP_MENU_ITEMS; i++) {
        swprintf(items[i].text, ARRAYSIZE(items[i].text), L"Item %d", i);
        items[i].enabled = TRUE;
        items[i].command_id = i + 1;
    }
    items[0].header = TRUE;
    items[2].enabled = FALSE;
    items[3].separator = TRUE;
    items[1].submenu_id = 1;
    HICON source = LoadIconW(NULL, IDI_APPLICATION);
    AsBitmap *icon = as_bitmap_from_hicon(source, as_dpi_scale(16, dpi));
    if (!icon) {
        free(items);
        return FALSE;
    }
    items[1].icon = icon;
    wmemset(items[4].text, L'W', ARRAYSIZE(items[4].text) - 1);
    lstrcpynW(items[4].tooltip, L"Full window title", ARRAYSIZE(items[4].tooltip));
    AsMenuEntry child[1] = {{0}};
    lstrcpynW(child[0].text, L"Child command", ARRAYSIZE(child[0].text));
    child[0].enabled = TRUE;
    child[0].command_id = 999;
    AsMenuSubmenu sub = { 1, child, 1 };
    int selected = 0;
    POINT anchor = { GetSystemMetrics(SM_CXSCREEN) - 8, GetSystemMetrics(SM_CYSCREEN) - 8 };
    BOOL opened = as_popup_menu_show_with_submenus(instance, owner, items, AS_MAX_POPUP_MENU_ITEMS,
        &sub, 1, anchor, TRUE, FALSE, dpi, dark, selftest_select, NULL, &selected);
    free(items);
    if (!opened) {
        as_bitmap_destroy(icon);
        return FALSE;
    }
    handle_key(VK_DOWN);
    BOOL ok = g_root.count == AS_MAX_POPUP_MENU_ITEMS && g_root.hovered == 1 &&
        g_root.rows[1].icon && g_root.height <= g_work.bottom - g_work.top - px(32);
    AsMenuEntry *replacement = (AsMenuEntry *)calloc(AS_MAX_POPUP_MENU_ITEMS, sizeof(*replacement));
    if (replacement) {
        for (int i = 0; i < g_root.count; i++) replacement[i] = g_root.rows[i].entry;
        ok = as_popup_menu_replace_entries(replacement, AS_MAX_POPUP_MENU_ITEMS) && g_root.hovered == 1 && ok;
        free(replacement);
    } else {
        ok = FALSE;
    }
    handle_key(VK_DOWN);
    ok = ok && g_root.hovered == 4 && g_root.rows[4].clipped;
    if (row_visible(&g_root, 4)) {
        SendMessageW(g_root.hwnd, WM_TIMER, k_timer_tooltip, 0);
        ok = ok && IsWindowVisible(FindWindowW(L"AquaShellTrayTip", NULL));
    }
    handle_key(VK_UP);
    set_hover(&g_root, -1);
    RECT parent = g_root.rows[1].rc;
    SendMessageW(g_root.hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(parent.left + 2, parent.top + 2));
    ok = ok && g_root.hovered == 1 && !g_child.hwnd;
    SendMessageW(g_root.hwnd, WM_TIMER, k_timer_submenu, 0);
    ok = ok && g_child.hwnd;
    handle_key(VK_RIGHT);
    RECT bounds;
    ok = ok && g_keyboard == &g_child && g_child.hovered == 0 &&
        g_child.hwnd && GetWindowRect(g_child.hwnd, &bounds) && bounds.left >= g_work.left &&
        bounds.right <= g_work.right && bounds.bottom <= g_work.bottom && bounds.top >= g_work.top;
    handle_key(VK_LEFT);
    ok = ok && !g_child.hwnd && g_keyboard == &g_root && g_root.hovered == 1;
    if (g_root.pageable) {
        SendMessageW(g_root.hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)(SHORT)-WHEEL_DELTA), 0);
        ok = ok && g_root.first > 0;
        scroll_rows(&g_root, -AS_MAX_POPUP_MENU_ITEMS);
        SendMessageW(g_root.hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(g_root.width / 2, g_root.height - 8));
        SendMessageW(g_root.hwnd, WM_TIMER, k_timer_scroll, 0);
        ok = ok && g_root.first > 0;
        scroll_rows(&g_root, -AS_MAX_POPUP_MENU_ITEMS);
    }
    set_hover(&g_root, 0);
    move_selection(&g_root, -1);
    ok = ok && g_root.hovered == AS_MAX_POPUP_MENU_ITEMS - 1 && row_visible(&g_root, g_root.hovered);
    scroll_rows(&g_root, -AS_MAX_POPUP_MENU_ITEMS);
    set_hover(&g_root, 1);
    open_submenu(1, TRUE);
    handle_key(VK_RETURN);
    ok = ok && selected == 999 && !as_popup_menu_is_open();
    as_popup_menu_close();
    as_bitmap_destroy(icon);
    AsRenderStats after = as_render_get_stats();
    return ok && before.live_windows == after.live_windows && before.live_visuals == after.live_visuals &&
        before.live_bitmaps == after.live_bitmaps;
}
