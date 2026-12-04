#include "quick_look_trigger.h"
#include "../panels/quick_look_panel.h"
#include <exdisp.h>
#include <objbase.h>
#include <servprov.h>
#include <shlobj.h>
#include <shlguid.h>
#include <shobjidl.h>

namespace {

constexpr wchar_t k_dispatch_class[] = L"AquaShell.QuickLook.Dispatch";
constexpr wchar_t k_keyboard_class[] = L"AquaShell.QuickLook.Keyboard";
constexpr UINT k_open_request = WM_APP + 1;
constexpr UINT k_refresh_request = WM_APP + 2;
constexpr UINT k_worker_result = WM_APP + 3;
constexpr UINT k_show_preview = WM_APP + 4;
constexpr UINT k_close_preview = WM_APP + 5;
constexpr UINT k_preview_presented = WM_APP + 6;
constexpr UINT k_open_file_request = WM_APP + 7;
constexpr UINT k_navigate_preview = WM_APP + 8;
constexpr UINT_PTR k_selection_timer = 1;
constexpr UINT k_selection_settle_ms = 35;
constexpr DWORD k_max_selection_candidates = 32;

struct FileView {
    HWND source;
    HWND view;
    HWND focus;
    bool desktop;
};

enum class PreviewAction {
    refresh,
    show,
    open_file,
};

struct Lookup {
    FileView view;
    unsigned serial;
    LONG generation;
    PWSTR path;
    PreviewAction action;
    bool multiple;
};

enum class Selection {
    unknown,
    empty,
    file,
};

struct KeyboardState {
    FileView view;
    Selection selection;
    LONG generation;
    unsigned keys_down;
    unsigned eaten_keys;
    bool lookup_running;
    bool lookup_queued;
    PreviewAction pending;
    bool multiple;
    bool presentation_pending;
    bool refresh_posted;
    bool timer_armed;
};

static HINSTANCE g_instance;
static HWND g_dispatch;
static HWND g_keyboard_window;
static HANDLE g_keyboard_thread;
static HANDLE g_stop;
static HANDLE g_started;
static HHOOK g_keyboard_hook;
static BOOL g_keyboard_ready;
static SRWLOCK g_delivery_lock = SRWLOCK_INIT;
static unsigned g_serial;
static volatile LONG g_capture_generation;
static KeyboardState g_state;

static bool has_class(HWND window, const wchar_t *name)
{
    wchar_t actual[48];
    return GetClassNameW(window, actual, ARRAYSIZE(actual)) && wcscmp(actual, name) == 0;
}

static bool is_desktop(HWND window)
{
    return has_class(window, L"Progman") || has_class(window, L"WorkerW");
}

static bool is_explorer(HWND window)
{
    return has_class(window, L"CabinetWClass") || has_class(window, L"ExploreWClass");
}

static FileView focused_file_view()
{
    HWND source = GetForegroundWindow();
    if (!source) return {};
    bool desktop = is_desktop(source);
    if (!desktop && !is_explorer(source)) return {};

    GUITHREADINFO info = {};
    info.cbSize = sizeof(info);
    if (!GetGUIThreadInfo(0, &info) || !info.hwndFocus || info.hwndCaret ||
        (info.flags & (GUI_INMENUMODE | GUI_INMOVESIZE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE)))
        return {};
    if (!has_class(info.hwndFocus, L"DirectUIHWND") && !has_class(info.hwndFocus, L"SysListView32"))
        return {};

    HWND view = GetAncestor(info.hwndFocus, GA_PARENT);
    for (; view && view != source; view = GetAncestor(view, GA_PARENT)) {
        if (has_class(view, L"SHELLDLL_DefView")) {
            HWND root = GetAncestor(view, GA_ROOT);
            if (root == source || (desktop && is_desktop(root)))
                return {source, view, info.hwndFocus, desktop};
            break;
        }
    }
    return {};
}

static bool same_view(const FileView &a, const FileView &b)
{
    return a.source == b.source && a.view == b.view && a.focus == b.focus;
}

static PWSTR local_item_path(IShellItem *item)
{
    PWSTR path = nullptr;
    HRESULT status = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
    if (!path) return nullptr;

    bool drive_path = SUCCEEDED(status) &&
                      ((path[0] >= L'A' && path[0] <= L'Z') ||
                       (path[0] >= L'a' && path[0] <= L'z')) &&
                      path[1] == L':' && path[2] == L'\\';
    if (drive_path) {
        const wchar_t root[] = {path[0], L':', L'\\', L'\0'};
        UINT drive_type = GetDriveTypeW(root);
        if (drive_type == DRIVE_FIXED || drive_type == DRIVE_REMOVABLE ||
            drive_type == DRIVE_CDROM || drive_type == DRIVE_RAMDISK)
            return path;
    }
    CoTaskMemFree(path);
    return nullptr;
}

static PWSTR focused_selected_path(IFolderView2 *folder)
{
    int index = -1;
    PITEMID_CHILD pidl = nullptr;
    if (FAILED(folder->GetFocusedItem(&index)) || index < 0 ||
        FAILED(folder->Item(index, &pidl)) || !pidl)
        return nullptr;

    DWORD state = 0;
    HRESULT status = folder->GetSelectionState(pidl, &state);
    CoTaskMemFree(pidl);
    if (FAILED(status) || !(state & SVSI_SELECT)) return nullptr;

    IShellItem *item = nullptr;
    if (FAILED(folder->GetItem(index, IID_IShellItem, reinterpret_cast<void **>(&item))) || !item)
        return nullptr;
    PWSTR path = local_item_path(item);
    item->Release();
    return path;
}

static PWSTR selected_path(IDispatch *dispatch, const FileView &view, bool &multiple)
{
    IServiceProvider *services = nullptr;
    if (FAILED(dispatch->QueryInterface(IID_IServiceProvider, reinterpret_cast<void **>(&services))))
        return nullptr;

    IShellBrowser *browser = nullptr;
    HRESULT status = services->QueryService(SID_STopLevelBrowser, IID_IShellBrowser,
                                            reinterpret_cast<void **>(&browser));
    services->Release();
    if (FAILED(status)) return nullptr;

    IShellView *shell_view = nullptr;
    status = browser->QueryActiveShellView(&shell_view);
    browser->Release();
    if (FAILED(status) || !shell_view) return nullptr;

    // Explorer registers several tabs under one top-level HWND. Match the
    // actual view holding focus, rather than taking the first matching tab.
    HWND shell_view_window = nullptr;
    IFolderView2 *folder = nullptr;
    if (SUCCEEDED(shell_view->GetWindow(&shell_view_window)) && shell_view_window &&
        (shell_view_window == view.view || IsChild(shell_view_window, view.focus))) {
        shell_view->QueryInterface(IID_IFolderView2, reinterpret_cast<void **>(&folder));
    }
    shell_view->Release();
    if (!folder) return nullptr;

    IShellItemArray *selection = nullptr;
    status = folder->GetSelection(FALSE, &selection);
    PWSTR path = nullptr;
    if (SUCCEEDED(status) && selection) {
        DWORD count = 0;
        selection->GetCount(&count);
        multiple = count > 1;
        if (multiple) path = focused_selected_path(folder);
        for (DWORD index = 0; !path && index < count && index < k_max_selection_candidates; ++index) {
            IShellItem *item = nullptr;
            if (SUCCEEDED(selection->GetItemAt(index, &item)) && item) {
                path = local_item_path(item);
                item->Release();
            }
        }
        selection->Release();
    }
    folder->Release();
    return path;
}

static PWSTR shell_selection(const FileView &view, bool &multiple)
{
    IShellWindows *windows = nullptr;
    HRESULT status = CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
                                      IID_IShellWindows, reinterpret_cast<void **>(&windows));
    if (FAILED(status)) return nullptr;

    PWSTR path = nullptr;
    if (view.desktop) {
        VARIANT empty = {};
        LONG desktop_window = 0;
        IDispatch *dispatch = nullptr;
        if (SUCCEEDED(windows->FindWindowSW(&empty, &empty, SWC_DESKTOP, &desktop_window,
                                            SWFO_NEEDDISPATCH, &dispatch)) && dispatch) {
            path = selected_path(dispatch, view, multiple);
            dispatch->Release();
        }
    } else {
        LONG count = 0;
        windows->get_Count(&count);
        for (LONG index = 0; index < count && !path; ++index) {
            VARIANT position = {};
            position.vt = VT_I4;
            position.lVal = index;
            IDispatch *dispatch = nullptr;
            if (FAILED(windows->Item(position, &dispatch)) || !dispatch) continue;

            IWebBrowserApp *app = nullptr;
            if (SUCCEEDED(dispatch->QueryInterface(IID_IWebBrowserApp, reinterpret_cast<void **>(&app)))) {
                SHANDLE_PTR native_window = 0;
                if (SUCCEEDED(app->get_HWND(&native_window))) {
                    HWND window = reinterpret_cast<HWND>(native_window);
                    if (window == view.source || GetAncestor(window, GA_ROOT) == view.source)
                        path = selected_path(dispatch, view, multiple);
                }
                app->Release();
            }
            dispatch->Release();
        }
    }
    windows->Release();
    return path;
}

static void free_lookup(Lookup *job)
{
    CoTaskMemFree(job->path);
    HeapFree(GetProcessHeap(), 0, job);
}

static DWORD WINAPI selection_worker(void *param)
{
    auto *job = static_cast<Lookup *>(param);
    HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(apartment)) {
        if (same_view(job->view, focused_file_view()))
            job->path = shell_selection(job->view, job->multiple);
        CoUninitialize();
    }

    AcquireSRWLockShared(&g_delivery_lock);
    BOOL delivered = g_keyboard_window && job->serial == g_serial &&
                     PostMessageW(g_keyboard_window, k_worker_result, 0, reinterpret_cast<LPARAM>(job));
    ReleaseSRWLockShared(&g_delivery_lock);
    if (!delivered) free_lookup(job);
    return 0;
}

static void request_lookup()
{
    g_state.lookup_queued = true;
    if (!g_state.view.source || g_state.lookup_running) return;

    g_state.lookup_queued = false;
    auto *job = static_cast<Lookup *>(HeapAlloc(GetProcessHeap(), 0, sizeof(Lookup)));
    if (!job) {
        g_state.pending = PreviewAction::refresh;
        return;
    }
    *job = {g_state.view, g_serial, g_state.generation, nullptr, PreviewAction::refresh, false};
    HANDLE thread = CreateThread(nullptr, 0, selection_worker, job, 0, nullptr);
    if (!thread) {
        free_lookup(job);
        g_state.pending = PreviewAction::refresh;
        return;
    }
    g_state.lookup_running = true;
    CloseHandle(thread);
}

static void update_view(const FileView &view)
{
    if (!same_view(view, g_state.view)) {
        g_state.view = view;
        g_state.selection = Selection::unknown;
        g_state.pending = PreviewAction::refresh;
        g_state.presentation_pending = false;
        g_state.generation = InterlockedIncrement(&g_capture_generation);
    }

    HWND preview_source = as_quick_look_source();
    if (preview_source && preview_source != view.source)
        PostMessageW(g_dispatch, k_close_preview, reinterpret_cast<WPARAM>(preview_source), 0);
}

static void settle_selection()
{
    if (!g_state.timer_armed)
        g_state.timer_armed = SetTimer(g_keyboard_window, k_selection_timer, k_selection_settle_ms, nullptr) != 0;
    if (!g_state.timer_armed) request_lookup();
}

static void queue_refresh()
{
    if (!g_state.refresh_posted)
        g_state.refresh_posted = PostMessageW(g_keyboard_window, k_refresh_request, 0, 0) != FALSE;
}

static void handle_lookup(Lookup *job)
{
    g_state.lookup_running = false;
    update_view(focused_file_view());
    const bool current = job->generation == g_state.generation && same_view(job->view, g_state.view);
    if (current && !g_state.lookup_queued && !g_state.timer_armed) {
        g_state.selection = job->path ? Selection::file : Selection::empty;
        g_state.multiple = job->multiple;
        HWND preview_source = as_quick_look_source();
        job->action = g_state.pending;
        const bool opening = job->action == PreviewAction::show;
        if ((opening || preview_source == job->view.source) && job->path &&
            PostMessageW(g_dispatch, k_show_preview, 0, reinterpret_cast<LPARAM>(job))) {
            if (opening) g_state.presentation_pending = true;
            job = nullptr;
        } else if (preview_source == g_state.view.source && preview_source) {
            PostMessageW(g_dispatch, k_close_preview, reinterpret_cast<WPARAM>(preview_source), 0);
        }
        g_state.pending = PreviewAction::refresh;
    }
    if (job) free_lookup(job);
    if (g_state.lookup_queued) request_lookup();
}

static void cancel_pending_open()
{
    g_state.pending = PreviewAction::refresh;
    g_state.presentation_pending = false;
    g_state.generation = InterlockedIncrement(&g_capture_generation);
}

static bool plain_key()
{
    return !(GetAsyncKeyState(VK_SHIFT) & 0x8000) && !(GetAsyncKeyState(VK_CONTROL) & 0x8000) &&
           !(GetAsyncKeyState(VK_MENU) & 0x8000) && !(GetAsyncKeyState(VK_LWIN) & 0x8000) &&
           !(GetAsyncKeyState(VK_RWIN) & 0x8000);
}

static bool preview_navigation(DWORD key)
{
    return key >= VK_PRIOR && key <= VK_HOME;
}

static bool preview_extra_command(DWORD key)
{
    return key == VK_OEM_PLUS || key == VK_ADD ||
           key == VK_OEM_MINUS || key == VK_SUBTRACT ||
           key == '0' || key == VK_NUMPAD0 ||
           key == 'R' || key == 'P' || key == 'F' || key == VK_BACK;
}

static bool preview_extra_supported(DWORD key, LONG caps)
{
    if (key == 'F') return true;
    if (key == VK_BACK) return (caps & AS_QL_CAP_BACK) != 0;
    if (key == 'P') return (caps & AS_QL_CAP_PLAY) != 0;
    if (key == 'R') return (caps & AS_QL_CAP_ROTATE) != 0;
    if (key == VK_OEM_PLUS || key == VK_ADD || key == VK_OEM_MINUS || key == VK_SUBTRACT ||
        key == '0' || key == VK_NUMPAD0)
        return (caps & AS_QL_CAP_ZOOM) != 0;
    return false;
}

static unsigned command_key(DWORD key)
{
    if (key == VK_SPACE) return 1u << 0;
    if (key == VK_ESCAPE) return 1u << 1;
    if (key == VK_RETURN) return 1u << 2;
    if (preview_navigation(key)) return 1u << (3 + (key - VK_PRIOR));
    if (key == VK_OEM_PLUS || key == VK_ADD) return 1u << 7;
    if (key == VK_OEM_MINUS || key == VK_SUBTRACT) return 1u << 8;
    if (key == '0' || key == VK_NUMPAD0) return 1u << 9;
    if (key == 'R') return 1u << 10;
    if (key == 'P') return 1u << 11;
    if (key == 'F') return 1u << 12;
    if (key == VK_BACK) return 1u << 13;
    return 0;
}

static bool changes_selection(DWORD key)
{
    return (key >= VK_PRIOR && key <= VK_DOWN) || key == VK_TAB || key == VK_F2;
}

static bool handle_key(const KBDLLHOOKSTRUCT &input, bool up)
{
    const unsigned mask = command_key(input.vkCode);
    if (up) {
        const bool eaten = (g_state.eaten_keys & mask) != 0;
        g_state.keys_down &= ~mask;
        g_state.eaten_keys &= ~mask;
        return eaten;
    }

    if (!mask) {
        if (changes_selection(input.vkCode)) queue_refresh();
        return false;
    }
    if (g_state.keys_down & mask) return (g_state.eaten_keys & mask) != 0;
    g_state.keys_down |= mask;
    const bool navigation = preview_navigation(input.vkCode);
    const bool extra = preview_extra_command(input.vkCode);
    if ((input.flags & LLKHF_ALTDOWN) || !plain_key()) {
        if (navigation || input.vkCode == VK_SPACE) queue_refresh();
        return false;
    }

    const FileView view = focused_file_view();
    if (!view.source) return false;
    const bool known_view = same_view(view, g_state.view);
    HWND preview_source = as_quick_look_source();
    if (navigation) {
        if (preview_source == view.source &&
            PostMessageW(g_dispatch, k_navigate_preview, input.vkCode, reinterpret_cast<LPARAM>(preview_source))) {
            g_state.eaten_keys |= mask;
            return true;
        }
        queue_refresh();
        return false;
    }
    if (extra) {
        if (preview_source == view.source && preview_extra_supported(input.vkCode, as_quick_look_active_caps()) &&
            PostMessageW(g_dispatch, k_navigate_preview, input.vkCode, reinterpret_cast<LPARAM>(preview_source))) {
            g_state.eaten_keys |= mask;
            return true;
        }
        return false;
    }

    const bool opening = g_state.pending == PreviewAction::show || g_state.presentation_pending;
    if (preview_source == view.source || (known_view && opening)) {
        // Hand a confirmed single selection back to Explorer. Multiple or
        // changing selections need a fresh lookup to open only one item.
        const bool enter = input.vkCode == VK_RETURN;
        if (enter && preview_source == view.source &&
            (!known_view || g_state.selection != Selection::file || g_state.multiple ||
             g_state.refresh_posted || g_state.timer_armed || g_state.lookup_running || g_state.lookup_queued)) {
            if (!PostMessageW(g_keyboard_window, k_open_file_request, reinterpret_cast<WPARAM>(view.source), 0))
                return false;
            g_state.eaten_keys |= mask;
            return true;
        }
        if (!PostMessageW(g_keyboard_window, k_close_preview, reinterpret_cast<WPARAM>(view.source), 0))
            return false;
        if (enter) return false;
        g_state.eaten_keys |= mask;
        return true;
    }
    if (input.vkCode != VK_SPACE) return false;
    if (!PostMessageW(g_keyboard_window, k_open_request, reinterpret_cast<WPARAM>(view.source), 0)) return false;
    if (!known_view || g_state.selection != Selection::file || g_state.refresh_posted || g_state.timer_armed) return false;

    g_state.eaten_keys |= mask;
    return true;
}

static LRESULT CALLBACK keyboard_proc(int code, WPARAM message, LPARAM param)
{
    if (code == HC_ACTION && handle_key(*reinterpret_cast<const KBDLLHOOKSTRUCT *>(param),
                                        message == WM_KEYUP || message == WM_SYSKEYUP))
        return 1;
    return CallNextHookEx(nullptr, code, message, param);
}

static void CALLBACK shell_event(HWINEVENTHOOK, DWORD event, HWND window, LONG, LONG, DWORD, DWORD)
{
    if (event == EVENT_SYSTEM_FOREGROUND ||
        (g_state.view.view && (window == g_state.view.view || IsChild(g_state.view.view, window)))) {
        queue_refresh();
    } else if (event == EVENT_OBJECT_FOCUS) {
        HWND source = GetForegroundWindow();
        if (g_state.view.source || is_explorer(source) || is_desktop(source)) queue_refresh();
    }
}

static LRESULT CALLBACK hook_window_proc(HWND window, UINT message, WPARAM value, LPARAM param)
{
    switch (message) {
    case k_open_request:
    case k_open_file_request:
        update_view(focused_file_view());
        if (g_state.view.source && g_state.view.source == reinterpret_cast<HWND>(value)) {
            g_state.pending = message == k_open_request ? PreviewAction::show : PreviewAction::open_file;
            if (message == k_open_request) request_lookup();
            else settle_selection();
        }
        return 0;
    case k_close_preview:
        cancel_pending_open();
        PostMessageW(g_dispatch, message, value, 0);
        return 0;
    case k_refresh_request:
        g_state.refresh_posted = false;
        update_view(focused_file_view());
        if (g_state.view.source) {
            g_state.selection = Selection::unknown;
            settle_selection();
        }
        return 0;
    case WM_TIMER:
        if (value != k_selection_timer) break;
        KillTimer(window, k_selection_timer);
        g_state.timer_armed = false;
        update_view(focused_file_view());
        request_lookup();
        return 0;
    case k_worker_result:
        handle_lookup(reinterpret_cast<Lookup *>(param));
        return 0;
    case k_preview_presented:
        if (static_cast<LONG>(param) == g_state.generation) g_state.presentation_pending = false;
        return 0;
    }
    return DefWindowProcW(window, message, value, param);
}

static LRESULT CALLBACK dispatch_proc(HWND window, UINT message, WPARAM value, LPARAM param)
{
    switch (message) {
    case k_show_preview: {
        auto *job = reinterpret_cast<Lookup *>(param);
        if (InterlockedCompareExchange(&g_capture_generation, 0, 0) == job->generation &&
            (job->action == PreviewAction::show || as_quick_look_source() == job->view.source) &&
            same_view(job->view, focused_file_view())) {
            if (job->action == PreviewAction::open_file) as_quick_look_open_path(job->path);
            else as_quick_look_show(job->view.source, job->path);
        }
        if (job->action == PreviewAction::show)
            PostMessageW(g_keyboard_window, k_preview_presented, 0, job->generation);
        free_lookup(job);
        return 0;
    }
    case k_navigate_preview:
        if (as_quick_look_source() == reinterpret_cast<HWND>(param) &&
            focused_file_view().source == reinterpret_cast<HWND>(param))
            as_quick_look_command_key(static_cast<UINT>(value), FALSE);
        return 0;
    case k_close_preview:
        if (as_quick_look_source() == reinterpret_cast<HWND>(value)) as_quick_look_close();
        return 0;
    }
    return DefWindowProcW(window, message, value, param);
}

static HWND make_message_window(const wchar_t *name, WNDPROC proc)
{
    WNDCLASSW type = {};
    type.hInstance = g_instance;
    type.lpfnWndProc = proc;
    type.lpszClassName = name;
    if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    return CreateWindowExW(0, name, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, g_instance, nullptr);
}

static DWORD WINAPI keyboard_thread(void *)
{
    HWND window = make_message_window(k_keyboard_class, hook_window_proc);
    if (!window) {
        SetEvent(g_started);
        return 0;
    }

    AcquireSRWLockExclusive(&g_delivery_lock);
    g_keyboard_window = window;
    ReleaseSRWLockExclusive(&g_delivery_lock);
    g_keyboard_hook = SetWindowsHookExW(WH_KEYBOARD_LL, keyboard_proc, g_instance, 0);
    HWINEVENTHOOK foreground = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
                                              shell_event, 0, 0, WINEVENT_OUTOFCONTEXT);
    HWINEVENTHOOK focus = SetWinEventHook(EVENT_OBJECT_FOCUS, EVENT_OBJECT_SELECTIONWITHIN, nullptr,
                                         shell_event, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    g_keyboard_ready = g_keyboard_hook && foreground && focus;
    SetEvent(g_started);
    queue_refresh();

    MSG keyboard_message;
    while (g_keyboard_ready && WaitForSingleObject(g_stop, 0) == WAIT_TIMEOUT &&
           GetMessageW(&keyboard_message, nullptr, 0, 0) > 0)
        DispatchMessageW(&keyboard_message);
    if (focus) UnhookWinEvent(focus);
    if (foreground) UnhookWinEvent(foreground);
    if (g_keyboard_hook) UnhookWindowsHookEx(g_keyboard_hook);

    AcquireSRWLockExclusive(&g_delivery_lock);
    g_keyboard_window = nullptr;
    ReleaseSRWLockExclusive(&g_delivery_lock);
    MSG message;
    while (PeekMessageW(&message, window, k_worker_result, k_worker_result, PM_REMOVE))
        free_lookup(reinterpret_cast<Lookup *>(message.lParam));
    DestroyWindow(window);
    return 0;
}

} // namespace

extern "C" BOOL as_quick_look_trigger_start(HINSTANCE instance)
{
    if (g_keyboard_thread) return TRUE;
    g_instance = instance;
    g_state = {};
    g_state.generation = InterlockedIncrement(&g_capture_generation);
    AcquireSRWLockExclusive(&g_delivery_lock);
    ++g_serial;
    ReleaseSRWLockExclusive(&g_delivery_lock);
    g_keyboard_hook = nullptr;
    g_keyboard_ready = FALSE;
    g_dispatch = make_message_window(k_dispatch_class, dispatch_proc);
    g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_started = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (g_dispatch && g_stop && g_started)
        g_keyboard_thread = CreateThread(nullptr, 0, keyboard_thread, nullptr, 0, nullptr);
    if (g_keyboard_thread && WaitForSingleObject(g_started, INFINITE) == WAIT_OBJECT_0 && g_keyboard_ready)
        return TRUE;

    as_quick_look_trigger_stop();
    return FALSE;
}

extern "C" void as_quick_look_trigger_stop(void)
{
    if (g_keyboard_thread) {
        SetEvent(g_stop);
        // Wake GetMessage even when the hook thread has no input pending.
        AcquireSRWLockShared(&g_delivery_lock);
        if (g_keyboard_window) PostMessageW(g_keyboard_window, WM_NULL, 0, 0);
        ReleaseSRWLockShared(&g_delivery_lock);
        WaitForSingleObject(g_keyboard_thread, INFINITE);
        CloseHandle(g_keyboard_thread);
        g_keyboard_thread = nullptr;
    }
    if (g_started) CloseHandle(g_started);
    if (g_stop) CloseHandle(g_stop);
    g_started = g_stop = nullptr;

    if (g_dispatch) {
        MSG message;
        while (PeekMessageW(&message, g_dispatch, k_show_preview, k_show_preview, PM_REMOVE))
            free_lookup(reinterpret_cast<Lookup *>(message.lParam));
        DestroyWindow(g_dispatch);
        g_dispatch = nullptr;
    }
    as_quick_look_close();
}
