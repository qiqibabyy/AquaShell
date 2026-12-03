#include "dock_window_transition.h"
#include "dock_window_motion.h"
#include "../apps/dock_actions.h"
#include "../core/log.h"
#include "../render/render.h"
#include <dwmapi.h>
#include <math.h>

enum { k_preview_width = 560, k_preview_height = 360, k_recent_windows = 8 };
static const wchar_t k_overlay_class[] = L"AquaShell.DockWindowTransition";
static const double k_restore_handoff_sec = 0.045;

typedef struct {
    HWND target;
    DWORD target_pid;
    DWORD target_thread;
    HTHUMBNAIL thumbnails[AS_DOCK_GENIE_BANDS];
    RECT sources[AS_DOCK_GENIE_BANDS];
    RECT window;
    RECT icon;
    RECT overlay_bounds;
    AsDockMotionFrame last_frame;
    double start_sec;
    double duration_sec;
    BOOL action_sent;
    BOOL outline_visible;
    AsDockTransitionKind kind;
    AsDockWindowAnimation style;
} DockTransition;

typedef struct {
    HWND hwnd;
    DWORD pid;
    DWORD thread;
    RECT frame;
    RECT normal;
} RecentWindow;

static DockTransition g_transition;
static HWND g_overlay;
static AsWindow *g_visual_window;
static AsVisual *g_outline;
static AsVisual *g_title_bar;
static AsVisual *g_funnel[AS_DOCK_GENIE_BANDS];
static RecentWindow g_recent[k_recent_windows];
static unsigned g_recent_next;

static BOOL bounds_visible(const RECT *rc)
{
    return rc->right > rc->left && rc->bottom > rc->top &&
        MonitorFromRect(rc, MONITOR_DEFAULTTONULL) != NULL;
}

static BOOL source_is_current(const DockTransition *transition)
{
    DWORD pid = 0;
    return transition->target && GetWindowThreadProcessId(transition->target, &pid) == transition->target_thread &&
        pid == transition->target_pid;
}

static BOOL window_bounds(HWND target, DWORD pid, DWORD thread, RECT *rc)
{
    if (!IsIconic(target)) {
        if (SUCCEEDED(DwmGetWindowAttribute(target, DWMWA_EXTENDED_FRAME_BOUNDS, rc, sizeof(*rc))) &&
            bounds_visible(rc)) return TRUE;
        return GetWindowRect(target, rc) && bounds_visible(rc);
    }

    WINDOWPLACEMENT placement = { .length = sizeof(placement) };
    if (!GetWindowPlacement(target, &placement)) return FALSE;
    for (size_t i = 0; i < ARRAYSIZE(g_recent); i++) {
        const RecentWindow *recent = &g_recent[i];
        if (recent->hwnd == target && recent->pid == pid && recent->thread == thread &&
            EqualRect(&recent->normal, &placement.rcNormalPosition) && bounds_visible(&recent->frame)) {
            *rc = recent->frame;
            return TRUE;
        }
    }

    *rc = placement.rcNormalPosition;
    if (!(GetWindowLongPtrW(target, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) {
        MONITORINFO mi = { .cbSize = sizeof(mi) };
        HMONITOR monitor = MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST);
        if (!GetMonitorInfoW(monitor, &mi)) return FALSE;
        OffsetRect(rc, mi.rcWork.left - mi.rcMonitor.left, mi.rcWork.top - mi.rcMonitor.top);
    }
    return bounds_visible(rc);
}

static void remember_window_bounds(const DockTransition *transition)
{
    WINDOWPLACEMENT placement = { .length = sizeof(placement) };
    if (!GetWindowPlacement(transition->target, &placement)) return;
    RecentWindow *slot = NULL;
    for (size_t i = 0; i < ARRAYSIZE(g_recent); i++) {
        if (g_recent[i].hwnd == transition->target) {
            slot = &g_recent[i];
            break;
        }
    }
    if (!slot) slot = &g_recent[g_recent_next++ % k_recent_windows];
    *slot = (RecentWindow){ transition->target, transition->target_pid, transition->target_thread,
        transition->window, placement.rcNormalPosition };
}

static LRESULT CALLBACK overlay_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg) {
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    default: return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

static HWND create_overlay(void)
{
    HINSTANCE module = GetModuleHandleW(NULL);
    WNDCLASSW cls = { .lpfnWndProc = overlay_proc, .hInstance = module, .lpszClassName = k_overlay_class };
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return NULL;
    return CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP,
        k_overlay_class, L"", WS_POPUP | WS_DISABLED, 0, 0, 1, 1, NULL, NULL, module, NULL);
}

static BOOL thumbnail_allowed(HWND target)
{
    DWORD affinity = WDA_NONE;
    if (GetWindowDisplayAffinity(target, &affinity)) return affinity == WDA_NONE;
    if (GetLastError() == ERROR_ACCESS_DENIED) return FALSE;
    return !(GetWindowLongPtrW(target, GWL_EXSTYLE) & WS_EX_LAYERED);
}

static void drop_thumbnails(DockTransition *transition)
{
    for (int i = 0; i < AS_DOCK_GENIE_BANDS; i++) {
        if (!transition->thumbnails[i]) continue;
        DwmUnregisterThumbnail(transition->thumbnails[i]);
        transition->thumbnails[i] = NULL;
    }
}

static void try_thumbnails(DockTransition *transition, int count)
{
    if (!thumbnail_allowed(transition->target)) return;
    if (FAILED(DwmRegisterThumbnail(g_overlay, transition->target, &transition->thumbnails[0]))) return;
    SIZE size = {0};
    if (FAILED(DwmQueryThumbnailSourceSize(transition->thumbnails[0], &size)) || size.cx <= 0 || size.cy < count) {
        drop_thumbnails(transition);
        return;
    }
    for (int i = 1; i < count; i++) {
        if (FAILED(DwmRegisterThumbnail(g_overlay, transition->target, &transition->thumbnails[i]))) {
            drop_thumbnails(transition);
            return;
        }
        if (transition->thumbnails[i] == transition->thumbnails[0]) {
            transition->thumbnails[i] = NULL;
            drop_thumbnails(transition);
            return;
        }
    }
    for (int i = 0; i < count; i++) {
        transition->sources[i] = (RECT){ 0, size.cy * i / count, size.cx, size.cy * (i + 1) / count };
    }
}

static BOOL paint_funnel(DockTransition *transition, const AsDockMotionFrame *frame)
{
    for (int i = 0; i < frame->count; i++) {
        if (!g_funnel[i]) {
            AsVisual *strip = as_visual_create(g_visual_window);
            if (!strip || !as_visual_render_round_rect_in_canvas(strip, 24, 12, 0, 0, 24, 12, 0,
                    as_rgba(49, 57, 72, 215), as_rgba(218, 229, 241, 150), 0.45f)) {
                if (strip) as_visual_destroy(g_visual_window, strip);
                return FALSE;
            }
            g_funnel[i] = strip;
        }
        RECT rc = frame->band[i];
        as_visual_set_visible(g_funnel[i], !IsRectEmpty(&rc));
        as_visual_set_opacity(g_funnel[i], (float)frame->opacity / 255.0f);
        as_visual_set_transform(g_funnel[i],
            (float)(rc.left - transition->overlay_bounds.left), (float)(rc.top - transition->overlay_bounds.top),
            (float)(rc.right - rc.left) / 24.0f, (float)(rc.bottom - rc.top) / 12.0f);
    }
    return as_window_commit(g_visual_window);
}

static BOOL paint_outline(DockTransition *transition, const AsDockMotionFrame *frame)
{
    if (!g_visual_window) g_visual_window = as_window_attach(g_overlay);
    if (!g_visual_window) return FALSE;
    if (frame->count > 1) {
        transition->outline_visible = TRUE;
        return paint_funnel(transition, frame);
    }
    if (!g_outline) {
        AsVisual *outline = as_visual_create(g_visual_window);
        if (!outline || !as_visual_render_round_rect_in_canvas(outline,
                k_preview_width, k_preview_height, 2.0f, 2.0f, k_preview_width - 4.0f,
                k_preview_height - 4.0f, 14.0f, as_rgba(49, 57, 72, 205),
                as_rgba(218, 229, 241, 224), 3.0f)) {
            if (outline) as_visual_destroy(g_visual_window, outline);
            return FALSE;
        }
        g_outline = outline;
        AsVisual *title_bar = as_visual_create(g_visual_window);
        if (title_bar && as_visual_render_round_rect_in_canvas(title_bar, k_preview_width, k_preview_height,
                20.0f, 19.0f, k_preview_width - 40.0f, 21.0f, 7.0f,
                as_rgba(205, 220, 237, 64), as_rgba(0, 0, 0, 0), 0.0f)) {
            g_title_bar = title_bar;
        } else if (title_bar) {
            as_visual_destroy(g_visual_window, title_bar);
        }
    }

    RECT box = frame->band[0];
    float x = (float)(box.left - transition->overlay_bounds.left);
    float y = (float)(box.top - transition->overlay_bounds.top);
    float scale_x = (float)(box.right - box.left) / k_preview_width;
    float scale_y = (float)(box.bottom - box.top) / k_preview_height;
    for (int i = 0; i < 2; i++) {
        AsVisual *visual = i == 0 ? g_outline : g_title_bar;
        if (!visual) continue;
        as_visual_set_transform(visual, x, y, scale_x, scale_y);
        as_visual_set_opacity(visual, (float)frame->opacity / 255.0f);
        if (!transition->outline_visible) as_visual_set_visible(visual, TRUE);
    }
    transition->outline_visible = TRUE;
    return as_window_commit(g_visual_window);
}

/* DWM can preserve the source aspect ratio. Center-crop each strip to fill
 * its destination so the funnel bands meet without visible empty space. */
static RECT fit_band_source(RECT source, RECT destination)
{
    LONG sw = source.right - source.left, sh = source.bottom - source.top;
    LONG dw = destination.right - destination.left, dh = destination.bottom - destination.top;
    if ((LONGLONG)sw * dh > (LONGLONG)sh * dw) {
        LONG width = (LONG)((LONGLONG)sh * dw / dh);
        if (width < 1) width = 1;
        source.left += (sw - width) / 2;
        source.right = source.left + width;
    } else {
        LONG height = (LONG)((LONGLONG)sw * dh / dw);
        if (height < 1) height = 1;
        source.top += (sh - height) / 2;
        source.bottom = source.top + height;
    }
    return source;
}

static BOOL update_thumbnails(const DockTransition *transition, const AsDockMotionFrame *frame)
{
    for (int i = 0; i < frame->count; i++) {
        RECT rc = frame->band[i];
        if (frame->opacity == transition->last_frame.opacity && EqualRect(&rc, &transition->last_frame.band[i])) {
            continue;
        }
        OffsetRect(&rc, -transition->overlay_bounds.left, -transition->overlay_bounds.top);
        DWM_THUMBNAIL_PROPERTIES props = {
            .dwFlags = DWM_TNP_OPACITY | DWM_TNP_VISIBLE,
            .rcDestination = rc,
            .rcSource = transition->sources[i],
            .opacity = frame->opacity,
            .fVisible = frame->opacity != 0 && !IsRectEmpty(&rc)
        };
        if (props.fVisible) props.dwFlags |= DWM_TNP_RECTDESTINATION;
        if (transition->style == AS_DOCK_WINDOW_ANIMATION_GENIE && props.fVisible) {
            props.dwFlags |= DWM_TNP_RECTSOURCE;
            props.rcSource = fit_band_source(props.rcSource, rc);
        }
        if (FAILED(DwmUpdateThumbnailProperties(transition->thumbnails[i], &props))) return FALSE;
    }
    return TRUE;
}

static BOOL present_frame(DockTransition *transition, float progress)
{
    AsDockMotionFrame frame = as_dock_motion_frame(transition->window, transition->icon, transition->style,
        transition->kind == AS_DOCK_TRANSITION_MINIMIZE, transition->kind == AS_DOCK_TRANSITION_OPEN, progress);
    if (transition->thumbnails[0]) {
        if (!update_thumbnails(transition, &frame)) {
            drop_thumbnails(transition);
        }
    }
    if (!transition->thumbnails[0] && !paint_outline(transition, &frame)) return FALSE;
    transition->last_frame = frame;
    return TRUE;
}

static void send_window_action(DockTransition *transition)
{
    if (transition->action_sent || !source_is_current(transition)) return;
    transition->action_sent = TRUE;
    if (transition->kind == AS_DOCK_TRANSITION_MINIMIZE) {
        if (!IsIconic(transition->target)) as_window_minimize(transition->target);
    } else if (transition->kind == AS_DOCK_TRANSITION_RESTORE) {
        HWND target = transition->target;
        if (!IsIconic(target)) return;
        int command = (GetWindowLongPtrW(target, GWL_EXSTYLE) & WS_EX_NOACTIVATE) ? SW_SHOWNOACTIVATE : SW_RESTORE;
        ShowWindowAsync(target, command);
    }
}

static void hide_overlay(DockTransition *transition)
{
    ShowWindow(g_overlay, SW_HIDE);
    drop_thumbnails(transition);
    if (transition->outline_visible) {
        if (g_outline) as_visual_set_visible(g_outline, FALSE);
        if (g_title_bar) as_visual_set_visible(g_title_bar, FALSE);
        for (int i = 0; i < AS_DOCK_GENIE_BANDS; i++) {
            if (g_funnel[i]) as_visual_set_visible(g_funnel[i], FALSE);
        }
        as_window_commit(g_visual_window);
    }
}

BOOL as_dock_transition_begin(HWND target, RECT dock_icon, AsDockTransitionKind kind, AsDockWindowAnimation style)
{
    if (style == AS_DOCK_WINDOW_ANIMATION_OFF ||
        !target || !IsWindowVisible(target) || !bounds_visible(&dock_icon)) return FALSE;
    if (g_transition.target == target && g_transition.kind == kind && g_transition.style == style &&
        source_is_current(&g_transition)) return TRUE;
    if ((kind == AS_DOCK_TRANSITION_RESTORE) != (IsIconic(target) != FALSE)) return FALSE;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(target, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return FALSE;
    }

    as_dock_transition_finish();
    DockTransition next = { .target = target, .kind = kind, .style = style, .icon = dock_icon };
    next.target_thread = GetWindowThreadProcessId(target, &next.target_pid);
    if (!next.target_thread || !window_bounds(target, next.target_pid, next.target_thread, &next.window)) {
        return FALSE;
    }

    next.overlay_bounds = next.window;
    next.duration_sec = 0.170;
    if (style == AS_DOCK_WINDOW_ANIMATION_FADE) {
        next.duration_sec = 0.135;
    } else {
        UnionRect(&next.overlay_bounds, &next.window, &dock_icon);
        if (style == AS_DOCK_WINDOW_ANIMATION_GENIE) next.duration_sec = 0.230;
    }
    if (!g_overlay) g_overlay = create_overlay();
    if (!g_overlay) return FALSE;
    RECT bounds = next.overlay_bounds;
    /* Size the host once. Per-frame changes are confined to its compositor content. */
    if (!SetWindowPos(g_overlay, HWND_TOPMOST, bounds.left, bounds.top,
            bounds.right - bounds.left, bounds.bottom - bounds.top, SWP_NOACTIVATE | SWP_NOOWNERZORDER)) return FALSE;
    if (!(kind == AS_DOCK_TRANSITION_OPEN && style == AS_DOCK_WINDOW_ANIMATION_FADE)) {
        int count = style == AS_DOCK_WINDOW_ANIMATION_GENIE ? AS_DOCK_GENIE_BANDS : 1;
        try_thumbnails(&next, count);
    }
    if (!present_frame(&next, 0.0f)) {
        hide_overlay(&next);
        return FALSE;
    }

    ShowWindow(g_overlay, SW_SHOWNOACTIVATE);
    next.start_sec = as_render_qpc_seconds();
    if (kind == AS_DOCK_TRANSITION_MINIMIZE) remember_window_bounds(&next);
    g_transition = next;
    return TRUE;
}

BOOL as_dock_transition_active(void)
{
    return g_transition.target != NULL;
}

void as_dock_transition_step(double now_sec)
{
    DockTransition *transition = &g_transition;
    if (!transition->target) return;
    if (!source_is_current(transition)) {
        as_dock_transition_finish();
        return;
    }

    double elapsed = now_sec - transition->start_sec;
    float progress = (float)fmin(1.0, fmax(0.0, elapsed / transition->duration_sec));
    if (progress >= 1.0f) {
        send_window_action(transition);
        if (transition->kind == AS_DOCK_TRANSITION_RESTORE && IsIconic(transition->target) &&
            elapsed < transition->duration_sec + k_restore_handoff_sec && present_frame(transition, 1.0f)) {
            return;
        }
        as_dock_transition_finish();
        return;
    }
    if (!present_frame(transition, progress)) {
        as_dock_transition_finish();
        return;
    }

    /* Hand off during the effect so Windows can apply the state change in parallel. */
    if (!transition->action_sent &&
        ((transition->kind == AS_DOCK_TRANSITION_MINIMIZE && elapsed >= 0.012) ||
         (transition->kind == AS_DOCK_TRANSITION_RESTORE && progress >= 0.35f))) {
        send_window_action(transition);
    }
}

void as_dock_transition_finish(void)
{
    if (!g_transition.target) return;
    DockTransition previous = g_transition;
    g_transition = (DockTransition){0};
    hide_overlay(&previous);
    send_window_action(&previous);
}

void as_dock_transition_shutdown(void)
{
    as_dock_transition_finish();
    as_window_destroy(g_visual_window);
    g_visual_window = NULL;
    g_outline = NULL;
    g_title_bar = NULL;
    for (int i = 0; i < AS_DOCK_GENIE_BANDS; i++) g_funnel[i] = NULL;
    if (g_overlay) DestroyWindow(g_overlay);
    g_overlay = NULL;
}

static void drain_fixture_messages(HWND fixture)
{
    MSG msg;
    while (PeekMessageW(&msg, fixture, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            PostQuitMessage((int)msg.wParam);
            break;
        }
        DispatchMessageW(&msg);
    }
}

static BOOL measure_transition_frames(DockTransition *transition)
{
    const int frames = 24;
    double total = 0.0;
    double longest = 0.0;
    for (int i = 1; i < frames; i++) {
        as_render_wait_frame(24);
        double start = as_render_qpc_seconds();
        if (!present_frame(transition, (float)i / frames)) return FALSE;
        double elapsed = (as_render_qpc_seconds() - start) * 1000.0;
        total += elapsed;
        if (elapsed > longest) longest = elapsed;
    }
    as_log_info("Dock transition frame submit (style=%d, thumbnails=%d): average %.3f ms, max %.3f ms",
        (int)transition->style, transition->thumbnails[0] != NULL, total / (frames - 1), longest);
    return TRUE;
}

static BOOL selftest_motion_shapes(RECT window, RECT icon)
{
    AsDockMotionFrame start = as_dock_motion_frame(window, icon, AS_DOCK_WINDOW_ANIMATION_SCALE, TRUE, FALSE, 0);
    AsDockMotionFrame end = as_dock_motion_frame(window, icon, AS_DOCK_WINDOW_ANIMATION_SCALE, TRUE, FALSE, 1);
    if (start.count != 1 || !EqualRect(&start.band[0], &window) || !EqualRect(&end.band[0], &icon)) return FALSE;

    AsDockMotionFrame fade = as_dock_motion_frame(window, icon, AS_DOCK_WINDOW_ANIMATION_FADE, FALSE, FALSE, 0.5f);
    if (fade.count != 1 || !EqualRect(&fade.band[0], &window) || fade.opacity == 0 || fade.opacity == 255) return FALSE;

    AsDockMotionFrame funnel = as_dock_motion_frame(window, icon, AS_DOCK_WINDOW_ANIMATION_GENIE, TRUE, FALSE, 0.5f);
    if (funnel.count != AS_DOCK_GENIE_BANDS) return FALSE;
    for (int i = 1; i < funnel.count; i++) {
        if (funnel.band[i].top != funnel.band[i - 1].bottom) return FALSE;
    }
    const RECT *last = &funnel.band[funnel.count - 1];
    return last->right - last->left < funnel.band[0].right - funnel.band[0].left;
}

BOOL as_dock_transition_selftest(HINSTANCE instance)
{
    static const wchar_t k_fixture_class[] = L"AquaShell.TransitionFixture";
    WNDCLASSW cls = {
        .lpfnWndProc = DefWindowProcW,
        .hInstance = instance,
        .hbrBackground = (HBRUSH)(COLOR_WINDOW + 1),
        .lpszClassName = k_fixture_class
    };
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return FALSE;

    MONITORINFO mi = { .cbSize = sizeof(mi) };
    if (!GetMonitorInfoW(MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi)) return FALSE;
    int x = mi.rcWork.left + 48;
    int y = mi.rcWork.top + 48;
    HWND fixture = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, k_fixture_class, L"",
        WS_POPUP, x, y, 280, 190, NULL, NULL, instance, NULL);
    if (!fixture) return FALSE;
    ShowWindow(fixture, SW_SHOWNOACTIVATE);
    UpdateWindow(fixture);
    RECT icon = { x + 96, y + 218, x + 144, y + 266 };

    const char *stage = "motion geometry";
    BOOL ok = FALSE;
    RECT target;
    if (!GetWindowRect(fixture, &target) || !selftest_motion_shapes(target, icon)) goto done;

    stage = "opening";
    RECT host_before, host_after;
    HWND overlay = NULL;
    for (AsDockWindowAnimation style = AS_DOCK_WINDOW_ANIMATION_SCALE; style < AS_DOCK_WINDOW_ANIMATION_OFF; style++) {
        if (!as_dock_transition_begin(fixture, icon, AS_DOCK_TRANSITION_OPEN, style)) goto done;
        if (!overlay) overlay = g_overlay;
        if (overlay != g_overlay || !GetWindowRect(overlay, &host_before)) goto done;
        if (style == AS_DOCK_WINDOW_ANIMATION_SCALE && !EqualRect(&g_transition.last_frame.band[0], &icon)) goto done;
        as_dock_transition_step(g_transition.start_sec + g_transition.duration_sec * 0.35);
        if (!GetWindowRect(overlay, &host_after) || !EqualRect(&host_before, &host_after)) goto done;
        if (!measure_transition_frames(&g_transition)) goto done;
        as_dock_transition_step(g_transition.start_sec + g_transition.duration_sec + 0.01);
        if (as_dock_transition_active() || IsWindowVisible(overlay) || IsIconic(fixture)) goto done;
    }
    if (as_dock_transition_begin(fixture, icon, AS_DOCK_TRANSITION_OPEN, AS_DOCK_WINDOW_ANIMATION_OFF)) goto done;

    stage = "minimizing";
    if (!as_dock_transition_begin(fixture, icon, AS_DOCK_TRANSITION_MINIMIZE, AS_DOCK_WINDOW_ANIMATION_SCALE)) goto done;
    if (overlay != g_overlay) goto done;
    as_dock_transition_step(g_transition.start_sec + 0.008);
    if (g_transition.action_sent || IsIconic(fixture)) goto done;
    as_dock_transition_step(g_transition.start_sec + 0.05);
    drain_fixture_messages(fixture);
    if (!g_transition.action_sent || !IsIconic(fixture)) goto done;
    as_dock_transition_step(g_transition.start_sec + g_transition.duration_sec + 0.01);
    if (as_dock_transition_active() || IsWindowVisible(overlay)) goto done;

    stage = "restoring";
    if (!as_dock_transition_begin(fixture, icon, AS_DOCK_TRANSITION_RESTORE, AS_DOCK_WINDOW_ANIMATION_SCALE)) goto done;
    if (!EqualRect(&g_transition.last_frame.band[0], &icon) || !IsIconic(fixture)) goto done;
    as_dock_transition_step(g_transition.start_sec + g_transition.duration_sec * 0.4);
    drain_fixture_messages(fixture);
    if (!g_transition.action_sent || IsIconic(fixture) ||
        GetForegroundWindow() == fixture || !as_dock_transition_active()) goto done;
    as_dock_transition_step(g_transition.start_sec + g_transition.duration_sec + 0.01);
    if (as_dock_transition_active() || IsWindowVisible(overlay)) goto done;

    stage = "delayed restore handoff";
    for (int timeout = 0; timeout < 2; timeout++) {
        ShowWindow(fixture, SW_SHOWMINNOACTIVE);
        if (!IsIconic(fixture) ||
            !as_dock_transition_begin(fixture, icon, AS_DOCK_TRANSITION_RESTORE, AS_DOCK_WINDOW_ANIMATION_GENIE)) {
            goto done;
        }
        /* Simulate a restore already queued on a busy application thread. */
        g_transition.action_sent = TRUE;
        double animation_end = g_transition.start_sec + g_transition.duration_sec;
        as_dock_transition_step(animation_end + 0.01);
        if (!as_dock_transition_active() || !IsWindowVisible(overlay)) goto done;
        if (!timeout) ShowWindow(fixture, SW_SHOWNOACTIVATE);
        as_dock_transition_step(animation_end + (timeout ? k_restore_handoff_sec + 0.01 : 0.02));
        if (as_dock_transition_active() || IsWindowVisible(overlay)) goto done;
    }
    ShowWindow(fixture, SW_SHOWNOACTIVATE);

    stage = "protected window";
    if (SetWindowDisplayAffinity(fixture, WDA_EXCLUDEFROMCAPTURE)) {
        if (!as_dock_transition_begin(fixture, icon, AS_DOCK_TRANSITION_OPEN, AS_DOCK_WINDOW_ANIMATION_GENIE) ||
            g_transition.thumbnails[0] || !g_transition.outline_visible || !g_funnel[AS_DOCK_GENIE_BANDS - 1]) goto done;
        as_dock_transition_finish();
        SetWindowDisplayAffinity(fixture, WDA_NONE);
    }

    stage = "destroyed source";
    if (!as_dock_transition_begin(fixture, icon, AS_DOCK_TRANSITION_OPEN, AS_DOCK_WINDOW_ANIMATION_SCALE)) goto done;
    DestroyWindow(fixture);
    fixture = NULL;
    as_dock_transition_step(g_transition.start_sec + 0.02);
    if (as_dock_transition_active() || IsWindowVisible(overlay)) goto done;
    ok = TRUE;

done:
    as_dock_transition_shutdown();
    if (fixture) DestroyWindow(fixture);
    if (ok) as_log_info("SelfTest Dock window transition: styles, fixed host, minimize, async restore and handoff, destroyed source");
    else as_log_warn("SelfTest Dock window transition failed during %s", stage);
    return ok;
}
