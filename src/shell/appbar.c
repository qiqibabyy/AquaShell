#include "appbar.h"
#include "tray_host.h"

typedef struct {
    HWND window;
    RECT rect;
    UINT edge;
    BOOL registered;
    BOOL reserved;
} AppBarSlot;

static AppBarSlot g_slots[2];

static AppBarSlot *slot_for_edge(UINT edge)
{
    return &g_slots[edge == ABE_TOP ? 0 : 1];
}

static AppBarSlot *slot_for_window(HWND window)
{
    if (!window) return NULL;
    for (unsigned i = 0; i < ARRAYSIZE(g_slots); i++) {
        if (g_slots[i].registered && g_slots[i].window == window) {
            return &g_slots[i];
        }
    }
    return NULL;
}

RECT as_appbar_reserve(HWND window, UINT notification_msg, UINT edge, RECT monitor_rc, int thickness, BOOL *out_ok)
{
    RECT fallback = monitor_rc;
    if (edge == ABE_TOP) fallback.bottom = fallback.top + thickness;
    else fallback.top = fallback.bottom - thickness;

    if (!window || !IsWindow(window)) {
        if (out_ok) *out_ok = FALSE;
        return fallback;
    }

    AppBarSlot *slot = slot_for_edge(edge);
    if (slot->registered && slot->window != window) {
        as_appbar_remove_window(slot->window);
    }

    APPBARDATA abd = {0};
    abd.cbSize = sizeof(abd);
    abd.hWnd = window;
    abd.uCallbackMessage = notification_msg;

    as_tray_host_appbar_bypass_begin();
    if (!slot->registered) {
        if (!SHAppBarMessage(ABM_NEW, &abd)) {
            as_tray_host_appbar_bypass_end();
            if (out_ok) *out_ok = FALSE;
            return fallback;
        }
        slot->window = window;
        slot->edge = edge;
        slot->registered = TRUE;
        slot->reserved = FALSE;
    }

    abd.uEdge = edge;
    abd.rc = fallback;
    SHAppBarMessage(ABM_QUERYPOS, &abd);
    if (edge == ABE_TOP) abd.rc.bottom = abd.rc.top + thickness;
    else abd.rc.top = abd.rc.bottom - thickness;

    if (!slot->reserved || !EqualRect(&slot->rect, &abd.rc)) {
        SHAppBarMessage(ABM_SETPOS, &abd);
        slot->rect = abd.rc;
        slot->reserved = TRUE;
    }
    as_tray_host_appbar_bypass_end();

    if (out_ok) *out_ok = TRUE;
    return slot->rect;
}

void as_appbar_notify_activate(HWND window)
{
    AppBarSlot *slot = slot_for_window(window);
    if (!slot) return;
    APPBARDATA abd = {0};
    abd.cbSize = sizeof(abd);
    abd.hWnd = window;
    SHAppBarMessage(ABM_ACTIVATE, &abd);
}

void as_appbar_notify_pos_changed(HWND window)
{
    AppBarSlot *slot = slot_for_window(window);
    if (!slot) return;
    APPBARDATA abd = {0};
    abd.cbSize = sizeof(abd);
    abd.hWnd = window;
    SHAppBarMessage(ABM_WINDOWPOSCHANGED, &abd);
}

void as_appbar_remove_window(HWND window)
{
    AppBarSlot *slot = slot_for_window(window);
    if (!slot) return;
    if (IsWindow(slot->window)) {
        APPBARDATA abd = {0};
        abd.cbSize = sizeof(abd);
        abd.hWnd = slot->window;
        as_tray_host_appbar_bypass_begin();
        SHAppBarMessage(ABM_REMOVE, &abd);
        as_tray_host_appbar_bypass_end();
    }
    *slot = (AppBarSlot){0};
}

void as_appbar_remove_all(void)
{
    for (unsigned i = 0; i < ARRAYSIZE(g_slots); i++) {
        if (!g_slots[i].registered) continue;
        if (IsWindow(g_slots[i].window)) {
            APPBARDATA abd = {0};
            abd.cbSize = sizeof(abd);
            abd.hWnd = g_slots[i].window;
            as_tray_host_appbar_bypass_begin();
            SHAppBarMessage(ABM_REMOVE, &abd);
            as_tray_host_appbar_bypass_end();
        }
        g_slots[i] = (AppBarSlot){0};
    }
}

BOOL as_appbar_is_registered(HWND window)
{
    return slot_for_window(window) != NULL;
}
