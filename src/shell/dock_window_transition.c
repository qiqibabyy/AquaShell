#include "dock_window_transition.h"
#include "dock_window_motion.h"
#include "../apps/dock_actions.h"
#include "../core/log.h"
#include "../render/render.h"
#include "../render/transition_gpu.h"
#include <dwmapi.h>
#include <math.h>

enum { k_preview_width = 560, k_preview_height = 360, k_recent_windows = 8 };
static const wchar_t k_overlay_class[] = L"AquaShell.DockWindowTransition";
static const double k_minimize_action_sec = 0.010;
static const float k_restore_action_progress = 0.86f;
static const double k_restore_handoff_sec = 0.095;
static const double k_hard_timeout_margin_sec = 0.160;

typedef struct {
    HWND target;
    DWORD target_pid;
    DWORD target_thread;
    AsTransitionTexture *texture;
    BOOL owns_texture;
    BOOL captured_live;
    BOOL dwm_transitions_suppressed;
    RECT window;
    RECT icon;
    RECT overlay_bounds;
    AsDockMotionFrame last_frame;
    double start_sec;
    double duration_sec;
    BOOL action_sent;
    BOOL activated;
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
    AsTransitionTexture *texture;
} RecentWindow;

static DockTransition g_transition;
static HWND g_overlay;
static AsTransitionGpu *g_gpu;
static AsWindow *g_visual_window;
static AsVisual *g_outline;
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
    return transition->target &&
        GetWindowThreadProcessId(transition->target, &pid) == transition->target_thread &&
        pid == transition->target_pid;
}

static BOOL system_dark_preference(void)
{
    const AsConfig *cfg = as_config_store_get();
    if (!cfg) return TRUE;
    return cfg->general.theme != AS_THEME_LIGHT;
}

static BOOL capture_allowed(HWND target)
{
    DWORD affinity = WDA_NONE;
    if (GetWindowDisplayAffinity(target, &affinity)) return affinity == WDA_NONE;
    if (GetLastError() == ERROR_ACCESS_DENIED) return FALSE;
    return TRUE;
}

static RecentWindow *find_recent(HWND target, DWORD pid, DWORD thread)
{
    for (size_t i = 0; i < ARRAYSIZE(g_recent); i++) {
        if (g_recent[i].hwnd == target && g_recent[i].pid == pid && g_recent[i].thread == thread) {
            return &g_recent[i];
        }
    }
    return NULL;
}

static void clear_recent_slot(RecentWindow *slot)
{
    if (!slot) return;
    if (slot->texture) {
        as_transition_tex_destroy(slot->texture);
        slot->texture = NULL;
    }
    *slot = (RecentWindow){0};
}

static void clear_all_recent(void)
{
    for (size_t i = 0; i < ARRAYSIZE(g_recent); i++) {
        clear_recent_slot(&g_recent[i]);
    }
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
    RecentWindow *recent = find_recent(target, pid, thread);
    if (recent && EqualRect(&recent->normal, &placement.rcNormalPosition) && bounds_visible(&recent->frame)) {
        *rc = recent->frame;
        return TRUE;
    }

    MONITORINFO mi = { .cbSize = sizeof(mi) };
    HMONITOR monitor = MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST);
    if (!GetMonitorInfoW(monitor, &mi)) return FALSE;
    if ((placement.flags & WPF_RESTORETOMAXIMIZED) != 0) {
        *rc = mi.rcWork;
        return bounds_visible(rc);
    }

    *rc = placement.rcNormalPosition;
    if (!(GetWindowLongPtrW(target, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) {
        OffsetRect(rc, mi.rcWork.left - mi.rcMonitor.left, mi.rcWork.top - mi.rcMonitor.top);
    }
    return bounds_visible(rc);
}

static void remember_window_snapshot(DockTransition *transition)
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
    clear_recent_slot(slot);
    slot->hwnd = transition->target;
    slot->pid = transition->target_pid;
    slot->thread = transition->target_thread;
    slot->frame = transition->window;
    slot->normal = placement.rcNormalPosition;
    if (transition->captured_live && transition->texture && transition->owns_texture) {
        /* Transfer texture ownership to cache so subsequent restore starts in 0 ms. */
        slot->texture = transition->texture;
        transition->owns_texture = FALSE;
    }
}

static AsTransitionTexture *take_cached_texture(HWND target, DWORD pid, DWORD thread)
{
    RecentWindow *slot = find_recent(target, pid, thread);
    if (!slot || !slot->texture) return NULL;
    AsTransitionTexture *tex = slot->texture;
    slot->texture = NULL;
    return tex;
}

static void set_target_dwm_transitions(DockTransition *transition, BOOL suppress)
{
    if (!transition->target || !source_is_current(transition)) return;
    if (suppress) {
        if (transition->dwm_transitions_suppressed) return;
        BOOL disable = TRUE;
        if (SUCCEEDED(DwmSetWindowAttribute(transition->target,
                DWMWA_TRANSITIONS_FORCEDISABLED, &disable, sizeof(disable)))) {
            transition->dwm_transitions_suppressed = TRUE;
        }
    } else if (transition->dwm_transitions_suppressed) {
        BOOL disable = FALSE;
        DwmSetWindowAttribute(transition->target,
            DWMWA_TRANSITIONS_FORCEDISABLED, &disable, sizeof(disable));
        transition->dwm_transitions_suppressed = FALSE;
    }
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

/* Fallback DirectComposition outline when GPU shader pipeline is unavailable. */
static BOOL paint_fallback_outline(DockTransition *transition, const AsDockMotionFrame *frame)
{
    if (!g_visual_window) g_visual_window = as_window_attach(g_overlay);
    if (!g_visual_window) return FALSE;
    if (frame->count > 1) {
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
                (float)(rc.left - transition->overlay_bounds.left),
                (float)(rc.top - transition->overlay_bounds.top),
                (float)(rc.right - rc.left) / 24.0f, (float)(rc.bottom - rc.top) / 12.0f);
        }
        transition->outline_visible = TRUE;
        return as_window_commit(g_visual_window);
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
    }

    RECT box = frame->band[0];
    as_visual_set_transform(g_outline,
        (float)(box.left - transition->overlay_bounds.left),
        (float)(box.top - transition->overlay_bounds.top),
        (float)(box.right - box.left) / k_preview_width,
        (float)(box.bottom - box.top) / k_preview_height);
    as_visual_set_opacity(g_outline, (float)frame->opacity / 255.0f);
    if (!transition->outline_visible) as_visual_set_visible(g_outline, TRUE);
    transition->outline_visible = TRUE;
    return as_window_commit(g_visual_window);
}

static BOOL present_frame(DockTransition *transition, float progress)
{
    BOOL minimizing = transition->kind == AS_DOCK_TRANSITION_MINIMIZE;
    BOOL cold_open = transition->kind == AS_DOCK_TRANSITION_OPEN;
    AsDockMotionFrame frame = as_dock_motion_frame(transition->window, transition->icon,
        transition->style, minimizing, cold_open, progress);

    if (g_gpu && transition->texture) {
        AsTransitionMesh mesh = as_dock_motion_mesh(transition->window, transition->icon,
            transition->overlay_bounds, transition->style, minimizing, cold_open, progress);
        if (as_transition_gpu_render(g_gpu, transition->texture, &mesh)) {
            transition->last_frame = frame;
            return TRUE;
        }
    }

    if (!paint_fallback_outline(transition, &frame)) return FALSE;
    transition->last_frame = frame;
    return TRUE;
}

static void send_window_action(DockTransition *transition)
{
    if (transition->action_sent || !source_is_current(transition)) return;
    transition->action_sent = TRUE;
    if (transition->kind == AS_DOCK_TRANSITION_MINIMIZE) {
        if (!IsIconic(transition->target)) {
            set_target_dwm_transitions(transition, TRUE);
            as_window_minimize(transition->target);
        }
    } else if (transition->kind == AS_DOCK_TRANSITION_RESTORE) {
        HWND target = transition->target;
        if (!IsIconic(target)) return;
        set_target_dwm_transitions(transition, TRUE);
        if (GetWindowLongPtrW(target, GWL_EXSTYLE) & WS_EX_NOACTIVATE) {
            ShowWindowAsync(target, SW_SHOWNOACTIVATE);
        } else {
            /* Some apps (FlClash) ignore ShowWindow(SW_RESTORE); SC_RESTORE matches as_window_minimize */
            PostMessageW(target, WM_SYSCOMMAND, SC_RESTORE, 0);
        }
    }
}

static void activate_restored_window_if_needed(DockTransition *transition)
{
    if (transition->activated || transition->kind != AS_DOCK_TRANSITION_RESTORE) return;
    if (!source_is_current(transition)) return;
    transition->activated = TRUE;
    if (GetWindowLongPtrW(transition->target, GWL_EXSTYLE) & WS_EX_NOACTIVATE) return;
    as_window_activate(transition->target);
}

static void hide_overlay(DockTransition *transition)
{
    if (g_gpu) as_transition_gpu_clear(g_gpu);
    if (g_overlay) ShowWindow(g_overlay, SW_HIDE);
    if (transition->outline_visible && g_visual_window) {
        if (g_outline) as_visual_set_visible(g_outline, FALSE);
        for (int i = 0; i < AS_DOCK_GENIE_BANDS; i++) {
            if (g_funnel[i]) as_visual_set_visible(g_funnel[i], FALSE);
        }
        as_window_commit(g_visual_window);
    }
}

static void release_transition_texture(DockTransition *transition)
{
    if (transition->texture && transition->owns_texture) {
        as_transition_tex_destroy(transition->texture);
    }
    transition->texture = NULL;
    transition->owns_texture = FALSE;
}

static double transition_duration(AsDockWindowAnimation style, AsDockTransitionKind kind)
{
    if (style == AS_DOCK_WINDOW_ANIMATION_FADE) {
        if (kind == AS_DOCK_TRANSITION_MINIMIZE) return 0.180;
        if (kind == AS_DOCK_TRANSITION_RESTORE) return 0.195;
        return 0.175;
    }
    if (style == AS_DOCK_WINDOW_ANIMATION_GENIE) {
        if (kind == AS_DOCK_TRANSITION_MINIMIZE) return 0.310;
        if (kind == AS_DOCK_TRANSITION_RESTORE) return 0.320;
        return 0.240;
    }
    if (kind == AS_DOCK_TRANSITION_MINIMIZE) return 0.235;
    if (kind == AS_DOCK_TRANSITION_RESTORE) return 0.255;
    return 0.210;
}

static void prepare_texture(DockTransition *next)
{
    BOOL allowed = capture_allowed(next->target);
    if (next->kind == AS_DOCK_TRANSITION_RESTORE) {
        if (allowed) {
            AsTransitionTexture *cached = take_cached_texture(next->target, next->target_pid, next->target_thread);
            if (cached) {
                next->texture = cached;
                next->owns_texture = TRUE;
                next->captured_live = TRUE;
                return;
            }
        }
    } else if (allowed && !IsIconic(next->target)) {
        AsTransitionTexture *shot = as_transition_tex_capture(next->target, next->window,
            next->kind == AS_DOCK_TRANSITION_MINIMIZE);
        if (shot) {
            next->texture = shot;
            next->owns_texture = TRUE;
            next->captured_live = TRUE;
            return;
        }
    }

    int w = next->window.right - next->window.left;
    int h = next->window.bottom - next->window.top;
    next->texture = as_transition_tex_placeholder(w, h, system_dark_preference());
    next->owns_texture = (next->texture != NULL);
    next->captured_live = FALSE;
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
    next.duration_sec = transition_duration(style, kind);
    if (style == AS_DOCK_WINDOW_ANIMATION_FADE) {
        /* Extra margin for the subtle directional drift so the window never clips. */
        InflateRect(&next.overlay_bounds, 24, 24);
    } else {
        UnionRect(&next.overlay_bounds, &next.window, &dock_icon);
        InflateRect(&next.overlay_bounds, 4, 4);
    }

    if (!g_overlay) g_overlay = create_overlay();
    if (!g_overlay) return FALSE;
    if (!g_gpu) g_gpu = as_transition_gpu_create(g_overlay);

    RECT bounds = next.overlay_bounds;
    int overlay_w = bounds.right - bounds.left;
    int overlay_h = bounds.bottom - bounds.top;
    if (overlay_w <= 0 || overlay_h <= 0) return FALSE;

    /* Capture before showing the overlay so screen fallback sees the real window. */
    if (g_gpu) prepare_texture(&next);

    /* Size the host once. Per-frame changes stay strictly inside the GPU swap chain. */
    if (!SetWindowPos(g_overlay, HWND_TOPMOST, bounds.left, bounds.top,
            overlay_w, overlay_h, SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOREDRAW)) {
        release_transition_texture(&next);
        return FALSE;
    }
    if (g_gpu && !as_transition_gpu_resize(g_gpu, overlay_w, overlay_h)) {
        as_transition_gpu_destroy(g_gpu);
        g_gpu = NULL;
        release_transition_texture(&next);
    }

    if (!present_frame(&next, 0.0f)) {
        hide_overlay(&next);
        release_transition_texture(&next);
        return FALSE;
    }

    ShowWindow(g_overlay, SW_SHOWNOACTIVATE);
    next.start_sec = as_render_qpc_seconds();
    if (kind == AS_DOCK_TRANSITION_MINIMIZE) remember_window_snapshot(&next);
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
    if (elapsed < 0.0) elapsed = 0.0;
    if (elapsed >= transition->duration_sec + k_hard_timeout_margin_sec) {
        as_dock_transition_finish();
        return;
    }

    float progress = (float)fmin(1.0, elapsed / transition->duration_sec);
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

    /* Minimize hands off once frame 0 is on screen; restore hands off near full coverage. */
    if (!transition->action_sent &&
        ((transition->kind == AS_DOCK_TRANSITION_MINIMIZE && elapsed >= k_minimize_action_sec) ||
         (transition->kind == AS_DOCK_TRANSITION_RESTORE && progress >= k_restore_action_progress))) {
        send_window_action(transition);
    }
}

void as_dock_transition_finish(void)
{
    if (!g_transition.target) return;
    DockTransition previous = g_transition;
    g_transition = (DockTransition){0};
    send_window_action(&previous);
    activate_restored_window_if_needed(&previous);
    set_target_dwm_transitions(&previous, FALSE);
    hide_overlay(&previous);
    release_transition_texture(&previous);
}

void as_dock_transition_shutdown(void)
{
    as_dock_transition_finish();
    clear_all_recent();
    as_transition_gpu_destroy(g_gpu);
    g_gpu = NULL;
    as_window_destroy(g_visual_window);
    g_visual_window = NULL;
    g_outline = NULL;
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
    as_log_info("Dock transition frame submit (style=%d, gpu=%d, live=%d): average %.3f ms, max %.3f ms",
        (int)transition->style, g_gpu != NULL, transition->captured_live, total / (frames - 1), longest);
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
    if (!(last->right - last->left < funnel.band[0].right - funnel.band[0].left)) return FALSE;

    RECT origin = { window.left, window.top, icon.right, icon.bottom };
    AsTransitionMesh genie_mid = as_dock_motion_mesh(window, icon, origin,
        AS_DOCK_WINDOW_ANIMATION_GENIE, TRUE, FALSE, 0.45f);
    if (genie_mid.row_count != AS_DOCK_GENIE_MESH_ROWS + 1) return FALSE;
    float top_w = genie_mid.rows[0].right - genie_mid.rows[0].left;
    float bot_w = genie_mid.rows[genie_mid.row_count - 1].right - genie_mid.rows[genie_mid.row_count - 1].left;
    if (!(bot_w < top_w && genie_mid.opacity > 0.9f && !genie_mid.horizontal)) return FALSE;

    RECT left_win = { window.left + 120, window.top, window.right + 120, window.bottom };
    RECT left_icon = { window.left, window.top + 60, window.left + 48, window.top + 108 };
    RECT left_origin = { left_icon.left, left_win.top, left_win.right, left_win.bottom };
    AsTransitionMesh left_genie = as_dock_motion_mesh(left_win, left_icon, left_origin,
        AS_DOCK_WINDOW_ANIMATION_GENIE, TRUE, FALSE, 0.45f);
    if (!left_genie.horizontal || left_genie.row_count != AS_DOCK_GENIE_MESH_ROWS + 1) return FALSE;
    float left_h = left_genie.rows[0].right - left_genie.rows[0].left;
    float right_h = left_genie.rows[left_genie.row_count - 1].right - left_genie.rows[left_genie.row_count - 1].left;
    if (!(left_h < right_h && left_genie.opacity > 0.9f)) return FALSE;

    RECT right_icon = { window.right + 72, window.top + 60, window.right + 120, window.top + 108 };
    RECT right_origin = { window.left, window.top, right_icon.right, window.bottom };
    AsTransitionMesh right_genie = as_dock_motion_mesh(window, right_icon, right_origin,
        AS_DOCK_WINDOW_ANIMATION_GENIE, TRUE, FALSE, 0.45f);
    if (!right_genie.horizontal || right_genie.row_count != AS_DOCK_GENIE_MESH_ROWS + 1) return FALSE;
    float r_left_h = right_genie.rows[0].right - right_genie.rows[0].left;
    float r_right_h = right_genie.rows[right_genie.row_count - 1].right - right_genie.rows[right_genie.row_count - 1].left;
    return r_right_h < r_left_h && right_genie.opacity > 0.9f;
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
    as_dock_transition_step(g_transition.start_sec + 0.005);
    if (g_transition.action_sent || IsIconic(fixture)) goto done;
    as_dock_transition_step(g_transition.start_sec + 0.05);
    drain_fixture_messages(fixture);
    if (!g_transition.action_sent || !IsIconic(fixture)) goto done;
    as_dock_transition_step(g_transition.start_sec + g_transition.duration_sec + 0.01);
    if (as_dock_transition_active() || IsWindowVisible(overlay)) goto done;

    stage = "restoring";
    if (!as_dock_transition_begin(fixture, icon, AS_DOCK_TRANSITION_RESTORE, AS_DOCK_WINDOW_ANIMATION_SCALE)) goto done;
    if (!EqualRect(&g_transition.last_frame.band[0], &icon) || !IsIconic(fixture)) goto done;
    /* Before handoff threshold, real window stays hidden behind the expanding GPU texture. */
    as_dock_transition_step(g_transition.start_sec + g_transition.duration_sec * 0.40);
    if (g_transition.action_sent || !IsIconic(fixture)) goto done;
    as_dock_transition_step(g_transition.start_sec + g_transition.duration_sec * 0.90);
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
            g_transition.captured_live || (!g_transition.texture && !g_transition.outline_visible)) goto done;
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
    if (ok) as_log_info("SelfTest Dock window transition: GPU mesh, cached restore, handoff, protected & cleanup");
    else as_log_warn("SelfTest Dock window transition failed during %s", stage);
    return ok;
}
